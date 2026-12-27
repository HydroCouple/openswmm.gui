#include "layers/annotationlayer.h"
/**
 * @file      mapcanvas.cpp
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @brief     QGIS-style hybrid map canvas: raster buffer + QGraphicsView overlay.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "map/mapcanvas.h"
#include "layers/timeserieslayer.h"
#include "map/scalebarsettings.h"
#include "core/preferencesmanager.h"
#include "layers/swmmresultslayer.h"
#include "map/openswmmvisscene.h"
#include "map/openswmmvisgraphicsview.h"
#include "map/mapextent.h"
#include "map/mapundostack.h"
#include "map/mapsurfacenotifier.h"
#include "map/maprenderjob.h"
#include "map/mapoverlay.h"
#include "map/meshprofileoverlay.h"
#include "map/profilepathoverlay.h"
#include "map/selectionbeaconoverlay.h"
#include "map/tools/maptool.h"
#include "layers/gisvectorlayer.h"
#include "layers/openswmmvislayer.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "mesh/meshcellgeom.h"
#include "mesh/meshresult.h"
#include "layers/xyztilelayer.h"
#include "map/spatialreferencesystem.h"
#include "map/crsmanager.h"
#include "map/swmmlayerqsgrenderer.h"
#include "map/swmm2dresultsqsgrenderer.h"
#include "map/swmm2dmeshqsgrenderer.h"
#include "map/flowparticlenode.h"
#include "layers/swmm2dresultslayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "render/qsg2drenderstats.h"
#include "render/renderperf.h"
#include "render/isublayerhost.h" // moveSublayer()
#include "render/maskclipresolver.h"
#include "ui/panels/layertreecategories.h" // grouped insert (headless helper)

#include <QElapsedTimer>
#include <algorithm>
#include <cmath>
#include <limits>
#include <QQmlError>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickWidget>
#include <QQuickView>
#include <QQuickWindow>
#include <QSGSimpleTextureNode>
#include <QSGTexture>
#include <QSGTransformNode>

#include <QPainter>
#include <QPicture>
#include <QJsonDocument>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QKeyEvent>
#include <QResizeEvent>
#include <QPaintEvent>
#include <QtMath>
#include <QApplication>
#include <QHelpEvent>
#include <QToolTip>
#include <QVariantMap>
#include <QGestureEvent>
#include <QPinchGesture>
#include <QGuiApplication>
#include <QScreen>
#include <QWindow>
#include <QMutex>
#include <chrono>

#include <ogr_spatialref.h> // OGRCoordinateTransformation for fullExtent
#include <ogrsf_frmts.h>

// The map uses the GUI render loop. Images are implicitly shared and
// uploaded only when their content changes; viewport transforms move the
// existing texture. Scene-graph invalidation naturally recreates the texture.
class MapTextureItem final : public QQuickItem
{
public:
    /**
     * @param[in] parent Required Qt Quick parent for ownership/window association.
     * @brief Create content-bearing noninteractive texture item; initially no image/node.
     *   GUI-thread image assignments and render callbacks serialized by basic render loop.
     */
    explicit MapTextureItem(QQuickItem *parent) : QQuickItem(parent)
    {
        setFlag(ItemHasContents);
        setAcceptedMouseButtons(Qt::NoButton);
    }
    /**
     * @param[in] image Implicitly shared immutable image copied only if cacheKey differs, null
     *   clears on next sync.
     * @param[in] target Logical item-parent target rectangle, position and size applied on every
     *   call.
     * @note Changed image schedules update, unchanged image only view placement/size changes
     *   through Qt properties. Caller must not concurrently mutate shared image storage; no
     *   immediate upload or DPR conversion.
     */
    void setImage(const QImage &image, const QRectF &target)
    {
        setPosition(target.topLeft());
        setSize(target.size());
        if (image.cacheKey() != m_image.cacheKey()) {
            m_image = image;
            update();
        }
    }
    quint64 uploads = 0;

protected:
    /**
     * @param[in] old Optional previously created QSGSimpleTextureNode, Qt-owned exact type
     *   expected.
     * @return Reused/new Qt-owned texture node, null after deleting old for null image or failed
     *   texture creation. Unnamed paint data ignored.
     * @note Requires live QQuickWindow/render context. Upload only for new node/image key change,
     *   owns texture, linear filtering, rect=boundingRect. Increments uploads on successful texture
     *   creation, no GPU completion guarantee; geometry-only target change reuses texture.
     */
    QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *) override
    {
        if (m_image.isNull()) {
            delete old;
            return nullptr;
        }
        auto *node = static_cast<QSGSimpleTextureNode *>(old);
        if (!node)
            node = new QSGSimpleTextureNode;
        if (!old || m_uploadedKey != m_image.cacheKey()) {
            auto *texture = window()->createTextureFromImage(m_image);
            if (!texture) {
                delete node;
                return nullptr;
            }
            // The owning node releases the previous texture in setTexture().
            node->setTexture(texture);
            node->setOwnsTexture(true);
            node->setFiltering(QSGTexture::Linear);
            m_uploadedKey = m_image.cacheKey();
            ++uploads;
        }
        node->setRect(boundingRect());
        return node;
    }

private:
    QImage m_image;
    qint64 m_uploadedKey = 0;
};

// Embedded maps participate in the widget host's clipping and stacking (MDI
// tabs, splitters and dialogs). Keep them in that compositor: native child
// windows can retain stale uncovered regions when those widgets move/hide.
// Standalone maps can still use native presentation. Both surfaces retain the
// same GPU scene graph and GUI-thread synchronization.
class MapCompositionSurface final : public QWidget
{
public:
    /**
     * @param[in] parent Required live canvas widget owner; inspected for top-level-window status.
     * @brief Create 4 sample GPU composition host, native QQuickView only with basic loop and
     *   native override 1 or nonzero override plus top-level canvas; otherwise QQuickWidget.
     * @note OPENSWMM_FLOW_NATIVE_SURFACE=0 disables native, 1 forces within basic loop; child input
     *   transparent/no focus. Native window events forwarded by filter. Child/container owns
     *   window/widget, construction does not load QML/show surface. GUI-thread only.
     */
    explicit MapCompositionSurface(QWidget *parent) : QWidget(parent)
    {
        const QString native = qEnvironmentVariable("OPENSWMM_FLOW_NATIVE_SURFACE");
        if (qEnvironmentVariable("QSG_RENDER_LOOP") == QLatin1String("basic") &&
            native != QLatin1String("0") && (native == QLatin1String("1") || parent->isWindow())) {
            m_view = new QQuickView;
            m_view->setObjectName(QStringLiteral("flowMapNativeWindow"));
            auto format = m_view->format();
            format.setSamples(4);
            m_view->setFormat(format);
            m_view->setResizeMode(QQuickView::SizeRootObjectToView);
            m_child = QWidget::createWindowContainer(m_view, this);
            // Window-level input/focus flags can affect the containing Cocoa
            // window after embedding. Forward map input at the child window
            // instead, leaving the application's window flags untouched.
            m_view->installEventFilter(this);
        } else {
            m_widget = new QQuickWidget(this);
            m_child = m_widget;
            m_widget->setResizeMode(QQuickWidget::SizeRootObjectToView);
            auto format = m_widget->format();
            format.setSamples(4);
            m_widget->setFormat(format);
        }
        m_child->setAttribute(Qt::WA_TransparentForMouseEvents);
        m_child->setFocusPolicy(Qt::NoFocus);
    }
    /**
     * @param[in] url QML source URL passed directly to active Qt Quick host.
     * @brief Load/replace host QML source; errors remain on Qt host status, no independent
     *   validation or return. Existing root pointers must not be retained across replacement.
     */
    void setSource(const QUrl &url)
    {
        if (m_view)
            m_view->setSource(url);
        else
            m_widget->setSource(url);
    }
    /**
     * @return True only when active host QML status Ready; no scene render/capture readiness
     *   guarantee.
     */
    bool ready() const
    {
        return m_view ? m_view->status() == QQuickView::Ready
                      : m_widget->status() == QQuickWidget::Ready;
    }
    /**
     * @return True if constructed with QQuickView/window container, false for QQuickWidget.
     */
    bool nativeSurface() const { return m_view != nullptr; }
    /**
     * @return Borrowed active host QML root or null if not loaded/error. Host owns and can replace
     *   it.
     */
    QQuickItem *rootObject() const
    {
        return m_view ? m_view->rootObject() : m_widget->rootObject();
    }
    /**
     * @return Borrowed active host QML engine, host-owned; never free.
     */
    QQmlEngine *engine() const { return m_view ? m_view->engine() : m_widget->engine(); }
    /**
     * @return Borrowed active render window (QQuickView or QQuickWidget quickWindow), host-owned.
     */
    QQuickWindow *quickWindow() const { return m_view ? m_view : m_widget->quickWindow(); }
    /**
     * @param[in] color QColor copied to host, no validation.
     * @brief Set active host clear color; GUI thread, no forced immediate render or layer
     *   mutation.
     */
    void setClearColor(const QColor &color)
    {
        if (m_view)
            m_view->setColor(color);
        else
            m_widget->setClearColor(color);
    }
    /**
     * @return Synchronous GPU readback image from native grabWindow or widget grabFramebuffer,
     *   possibly null if unavailable. No error channel/readiness settling here; caller handles DPR
     *   tagging and capture counters.
     */
    QImage grabFramebuffer() { return m_view ? m_view->grabWindow() : m_widget->grabFramebuffer(); }

protected:
    /**
     * @param[in] event Required borrowed Qt resize event.
     * @brief Call QWidget base and fit child container/widget to whole surface rect. No map extent
     *   or layer refresh.
     */
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        m_child->setGeometry(rect());
    }
    /**
     * @param[in] watched Borrowed QObject being filtered; native view recognized by pointer.
     * @param[in] event Required borrowed Qt event.
     * @return True after synchronous forwarding of native view
     *   mouse/wheel/key/gesture/touch/enter/leave events to parent widget; otherwise
     *   QWidget::eventFilter result.
     * @note Same event pointer forwarded, no coordinate reconstruction/ownership transfer; parent
     *   must interpret widget-relative coordinates consistently. No reentry/lifetime guard beyond
     *   parentWidget lookup.
     */
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == m_view)
            switch (event->type()) {
            case QEvent::MouseButtonPress:
            case QEvent::MouseButtonRelease:
            case QEvent::MouseButtonDblClick:
            case QEvent::MouseMove:
            case QEvent::Wheel:
            case QEvent::KeyPress:
            case QEvent::KeyRelease:
            case QEvent::Gesture:
            case QEvent::GestureOverride:
            case QEvent::NativeGesture:
            case QEvent::TouchBegin:
            case QEvent::TouchUpdate:
            case QEvent::TouchEnd:
            case QEvent::TouchCancel:
            case QEvent::Enter:
            case QEvent::Leave:
                if (auto *canvas = parentWidget()) {
                    QCoreApplication::sendEvent(canvas, event);
                    return true;
                }
                break;
            default:
                break;
            }
        return QWidget::eventFilter(watched, event);
    }

private:
    QQuickView *m_view = nullptr;
    QQuickWidget *m_widget = nullptr;
    QWidget *m_child = nullptr;
};

struct MapCompositionTiming {
    QMutex mutex;
    bool active = false;
    quint64 frames = 0;
    qint64 previousRender = 0, previousSwap = 0;
    QVector<double> renders, swaps;
    /**
     * @param[in] value Whether future callback samples count.
     * @note Mutex-protected flag and previous-render/swap clocks reset; cumulative frame
     *   count/interval vectors retained. Can be called from GUI while render signals record.
     */
    void setActive(bool value)
    {
        QMutexLocker lock(&mutex);
        active = value;
        previousRender = previousSwap = 0;
    }
    /**
     * @param[in] swap True records swap emission interval, false render emission interval and
     *   increments frame count.
     * @note Uses steady-clock nanoseconds converted to milliseconds under mutex; inactive no-op.
     *   First sample seeds previous time, no interval. At 4096 samples drops oldest 1024 before
     *   append; counts not reset, unchecked overflow. Callback emission timing, not GUI queue
     *   latency or monitor display timing.
     */
    void record(bool swap)
    {
        const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
        QMutexLocker lock(&mutex);
        if (!active)
            return;
        auto &previous = swap ? previousSwap : previousRender;
        auto &series = swap ? swaps : renders;
        if (previous) {
            if (series.size() == 4096)
                series.remove(0, 1024);
            series.append((now - previous) / 1e6);
        }
        previous = now;
        if (!swap)
            ++frames;
    }
};

// Keep animated ribbons outside the cached hydraulic surface. This avoids
// drawing millions of unchanged water triangles on every animation frame.
class MapFlowParticleItem final : public QQuickItem
{
    Q_OBJECT
    Q_PROPERTY(quint64 displayedFrameRevision READ displayedFrameRevision)
public:
    /**
     * @param[in] parent Optional Qt Quick owner/visual parent; window association drives sync hook.
     * @brief Create particle content item, connect window tracking and start invalid
     *   displayed-revision sentinel. No layer binding or geometry creation yet.
     */
    explicit MapFlowParticleItem(QQuickItem *parent) : QQuickItem(parent)
    {
        setFlag(ItemHasContents);
        setObjectName(QStringLiteral("flowParticleItem"));
        connect(this, &QQuickItem::windowChanged, this, &MapFlowParticleItem::trackWindow);
        trackWindow(window());
    }
    /**
     * @brief Disconnect window synchronization callback; model/water remain externally owned.
     *   Shared weak node handle allows later scene-tree destruction without dereferencing destroyed
     *   item.
     */
    ~MapFlowParticleItem() override { disconnect(m_syncConnection); }
    /**
     * @return Revision of last synced particle frame, all-bits-one sentinel when none/unbound. Not
     *   reporting time, requested water revision, GPU completion or source readiness guarantee.
     */
    quint64 displayedFrameRevision() const { return m_displayedRevision; }
    /**
     * @param[in] layer Optional borrowed result layer guarded by QPointer; null unbinds.
     * @param[in] water Optional borrowed water renderer guarded by QPointer; required for valid
     *   particle rendering.
     * @note Equal pair no-op. Disconnect old layer→this hooks, bind streak/time/repaint to update,
     *   then schedule sync. No immediate node clear or model ownership change; current
     *   displayedRevision retained until later sync.
     */
    void setLayer(SWMM2DResultsLayer *layer, SWMM2DResultsQSGRenderer *water = nullptr,
                  OpenSWMM::Render::ResultVectorSublayer *row = nullptr)
    {
        if (m_layer == layer && m_water == water && m_row == row)
            return;
        // Null row: the native surface-velocity streaks. Else that vector row's streaks.
        m_row = row;
        if (m_layer)
            disconnect(m_layer, nullptr, this, nullptr);
        m_layer = layer;
        m_water = water;
        if (layer) {
            connect(layer, &SWMM2DResultsLayer::flowStreaksChanged, this, [this] { update(); });
            connect(layer, &SWMM2DResultsLayer::currentTimeChanged, this, [this] { update(); });
            connect(layer, &OpenSWMMVisLayer::repaintRequested, this, [this] { update(); });
        }
        update();
    }
    /**
     * @param[in] extent Canvas-map Y-up bounds copied without validation.
     * @param[in] size Logical item dimensions set directly, invalid/nonpositive not rejected here.
     * @note Equal extent/size no-op; else store/setSize/update. No geometry snapshot or extent
     *   signal.
     */
    void setView(const MapExtent &extent, QSizeF size)
    {
        if (m_extent == extent && this->size() == size)
            return;
        m_extent = extent;
        setSize(size);
        update();
    }

protected:
    /**
     * @param[in] old Optional previous derived Root transform node, exact family required,
     *   Qt-owned.
     * @return Qt-owned transform tree, null after deleting old and resetting revision/sync flag for
     *   missing layer/source/water, invalid extent/nonpositive width, disabled streaks or
     *   live-render gate. Height not explicitly gated.
     * @note Creates FlowParticleNode once, computes bbox-center precision anchor and map transform,
     *   then defers matching particle update to afterSynchronizing so water renderer has committed
     *   revision first. Host basic loop serializes layer access. No immediate vertex upload in this
     *   hook.
     */
    QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *) override
    {
        if (!m_layer || !m_layer->source() || !m_water || !m_extent.isValid() || width() <= 0 ||
            !m_layer->flowStreaksEnabled(m_row) ||
            (m_layer->source()->isLive() && !m_layer->liveRenderEnabled())) {
            delete old;
            m_displayedRevision = ~quint64(0);
            m_syncNeeded = false;
            return nullptr;
        }
        auto *root = static_cast<QSGTransformNode *>(old);
        if (!root)
            root = new Root(window(), m_nodeHandle);
        const double scale = width() / m_extent.width();
        const auto anchor = m_layer->m_sceneBBox.center();
        QMatrix4x4 matrix;
        matrix.scale(float(scale), float(height() / m_extent.height()));
        matrix.translate(float(anchor.x() - m_extent.xMin()), float(anchor.y() + m_extent.yMax()));
        root->setMatrix(matrix);
        m_syncNeeded = true;
        return root;
    }

private:
    // The render tree can outlive its item. Share only a weak node handle;
    // deleting a released tree must not dereference the destroyed QObject.
    using NodeHandle = std::shared_ptr<FlowParticleNode *>;
    struct Root final : QSGTransformNode {
        NodeHandle handle;
        /**
         * @param[in] window Borrowed render window for FlowParticleNode; render-resource context
         *   required.
         * @param[in] node Nonempty shared pointer-to-node handle moved into root, contents replaced
         *   with newly allocated child.
         * @brief Create owned particle child and publish weak shared handle without retaining item
         *   QObject. Root owns child via scene hierarchy.
         */
        Root(QQuickWindow *window, NodeHandle node) : handle(std::move(node))
        {
            *handle = new FlowParticleNode(window);
            appendChildNode(*handle);
        }
        /**
         * @brief Clear shared handle if it still points to this root first child, before QSG base
         *   deletes descendants. No item/model access or frame notification.
         */
        ~Root() override
        {
            if (*handle == firstChild())
                *handle = nullptr;
        }
    };
    /**
     * @param[in] window Optional new borrowed Qt Quick window; null disconnects without
     *   replacement.
     * @note Disconnect previous hook, connect afterSynchronizing using DirectConnection to
     *   syncParticles. Does not itself render/clear nodes or change model; callbacks execute on
     *   emitting render thread under Qt sync serialization.
     */
    void trackWindow(QQuickWindow *window)
    {
        disconnect(m_syncConnection);
        if (window)
            m_syncConnection = connect(window, &QQuickWindow::afterSynchronizing, this,
                                       &MapFlowParticleItem::syncParticles, Qt::DirectConnection);
    }
    /**
     * @brief After all item syncs, select particle frame matching committed water revision and
     *   upload appearance/geometry.
     * @note Missing node/layer/water resets displayed sentinel. Unchanged water revision and no
     *   pending sync no-op. Builds 2 pixel-margin scene view from stored positive width/extent
     *   scale, captures layer/style, premultiplied appearance handled downstream, uses flow
     *   interpolation/trail/width/fade. May return no matching frame and sentinel. Mutates node and
     *   layer particle presentation caches; no reporting-time/engine advance. Caller provides
     *   basic-loop serialized access and coherent live view.
     */
    void syncParticles()
    {
        auto *node = *m_nodeHandle;
        if (!node || !m_layer || !m_water) {
            m_displayedRevision = ~quint64(0);
            return;
        }
        if (!m_syncNeeded && m_displayedRevision == m_water->displayedFrameRevision())
            return;
        m_syncNeeded = false;
        // Dirty QQuickItems have no water-before-particles ordering. Select
        // their shared revision after every updatePaintNode has finished,
        // while Qt still holds the GUI thread, before this frame is rendered.
        const double scale = width() / m_extent.width(), margin = 2 / scale;
        const QRectF view =
            QRectF(m_extent.xMin(), -m_extent.yMax(), m_extent.width(), m_extent.height())
                .adjusted(-margin, -margin, margin, margin);
        const auto anchor = m_layer->m_sceneBBox.center();
        const auto *style = m_layer->flowStreakStyle(m_row);
        const auto frame =
            m_layer->flowParticles(m_row, view, scale, m_water->displayedFrameRevision());
        m_displayedRevision = frame ? frame->revision : ~quint64(0);
        OpenSWMM::Render::FlowParticleAppearance appearance;
        appearance.anchor = anchor;
        const double stroke = 2 * std::max(style->widthPx(), style->headWidthPx()) / scale;
        appearance.viewport = view.adjusted(-stroke, -stroke, stroke, stroke);
        appearance.color = style->color();
        appearance.opacity = m_layer->flowStreakOpacity(m_row);
        appearance.fade = true;
        appearance.taper = true;
        appearance.revision = qHash(QJsonDocument(style->toJson()).toJson(QJsonDocument::Compact));
        if (style->colorByMagnitude())
            appearance.colorForSpeed = [style](double speed) {
                return style->colorForSpeed(speed);
            };
        node->sync(frame, m_layer->flowParticleInterpolation(m_row, frame), scale,
                   style->trailDurationSeconds(), style->widthPx(), style->headWidthPx(),
                   style->lifetimeFadeSeconds(), 0, appearance);
    }
    QPointer<SWMM2DResultsLayer> m_layer;
    QPointer<OpenSWMM::Render::ResultVectorSublayer> m_row;
    QPointer<SWMM2DResultsQSGRenderer> m_water;
    MapExtent m_extent;
    quint64 m_displayedRevision = ~quint64(0);
    NodeHandle m_nodeHandle = std::make_shared<FlowParticleNode *>(nullptr);
    QMetaObject::Connection m_syncConnection;
    bool m_syncNeeded = false;
};

struct MapCompositionEntry {
    QPointer<OpenSWMMVisLayer> layer;
    QQuickItem *group = nullptr;
    MapTextureItem *mask = nullptr;
    MapTextureItem *scene = nullptr;
    SWMM2DResultsQSGRenderer *results = nullptr;
    MapFlowParticleItem *particles = nullptr;
    /// One item per vector row (other than the surface velocity) whose streaks are drawn.
    QList<MapFlowParticleItem *> rowParticles;
    QQuickItem *particleParent = nullptr;
    SWMM2DMeshQSGRenderer *mesh = nullptr;
    SWMMLayerQSGRenderer *network = nullptr;
    /**
     * @brief Delete root group (including mask/native renderers) and separate CPU-slice scene
     *   texture item.
     * @note Does not delete borrowed layer. Owner calls detach first for resource/model ownership
     *   handoff; destructor itself does not restore layer GPU flags. Render/item lifetime must be
     *   serialized.
     */
    ~MapCompositionEntry()
    {
        delete group;
        delete scene;
    }
    /**
     * @brief Unbind all existing particle/water/mesh/network items from borrowed model before group
     *   deletion.
     * @note Each renderer schedules its own invalidation; no direct layer deletion, CPU ownership
     *   reset or worker wait here.
     */
    void detach()
    {
        if (particles)
            particles->setLayer(nullptr);
        for (auto *item : std::as_const(rowParticles))
            item->setLayer(nullptr);
        if (results)
            results->setLayer(nullptr);
        if (mesh)
            mesh->setLayer(nullptr);
        if (network)
            network->setLayer(nullptr);
    }
};

// ---------------------------------------------------------------------------
// Constructor / Destructor
// ---------------------------------------------------------------------------

MapCanvas::MapCanvas(QWidget *parent)
    : QWidget(parent), m_scene(new OpenSWMMVisScene(this)), m_undoStack(new MapUndoStack(this)),
      m_refreshTimer(new QTimer(this))
{
    // IMapSurface signals for code that holds the canvas as the interface. Created before every
    // child but the scene, undo stack and refresh timer, so a tool can use it as a liveness guard:
    // it is gone once the canvas's teardown reaches the tool.
    m_surfaceNotifier = new MapSurfaceNotifier(this);
    connect(this, &MapCanvas::overlayStyleSelected, m_surfaceNotifier,
            &MapSurfaceNotifier::overlayStyleSelected);
    connect(this, &MapCanvas::extentChanged, m_surfaceNotifier, &MapSurfaceNotifier::extentChanged);
    connect(this, &MapCanvas::scaleChanged, m_surfaceNotifier, &MapSurfaceNotifier::scaleChanged);
    connect(this, &MapCanvas::canvasSRSChanged, m_surfaceNotifier,
            &MapSurfaceNotifier::canvasSRSChanged);
    connect(this, &MapCanvas::layerAdded, m_surfaceNotifier, &MapSurfaceNotifier::layerAdded);
    connect(this, &MapCanvas::layerRemoved, m_surfaceNotifier, &MapSurfaceNotifier::layerRemoved);
    connect(this, &MapCanvas::layerOrderChanged, m_surfaceNotifier,
            &MapSurfaceNotifier::layerOrderChanged);
    connect(this, &MapCanvas::sublayerOrderChanged, m_surfaceNotifier,
            &MapSurfaceNotifier::sublayerOrderChanged);
    connect(this, &MapCanvas::activeToolChanged, m_surfaceNotifier,
            &MapSurfaceNotifier::activeToolChanged);
    connect(this, &MapCanvas::cursorPositionChanged, m_surfaceNotifier,
            &MapSurfaceNotifier::cursorPositionChanged);

    m_compositionTiming = std::make_shared<MapCompositionTiming>();
    // Selection locator — canvas-owned; its flash drives overlay repaints.
    m_selectionBeacon = new SelectionBeaconOverlay(this);
    connect(m_selectionBeacon, &SelectionBeaconOverlay::needsRepaint, this,
            [this]() { invalidate(Overlay, QStringLiteral("selection-beacon")); });

    // ---- Widget setup ----
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    // A11y (UI redesign P9): the canvas is GPU-composited pixels; name it
    // and point assistive tech at the accessible per-feature routes.
    setAccessibleName(tr("Map canvas"));
    setAccessibleDescription(tr("Interactive map of the model. Arrow keys pan, plus and minus "
                                "zoom. Use the Attribute Table or Object Browser panels to reach "
                                "individual features with the keyboard or a screen reader."));
    setAttribute(Qt::WA_OpaquePaintEvent, true);

    // Pinch-to-zoom (touchscreen + macOS / Windows Precision touchpad).
    // Routed through event() → gestureEvent() → zoomAroundCursor so
    // behavior matches the existing wheel-zoom path and stays
    // tool-independent.
    grabGesture(Qt::PinchGesture);

    // Scene has no background — the MapCanvas raster buffer paints behind it.
    m_scene->setBackgroundBrush(Qt::NoBrush);

    // P2 — catch-all scene-dirty tracking: any item add/remove/move/visual
    // update marks the cached m_sceneBuffer stale so the next non-gesture
    // paint re-renders it. update() guarantees a repaint is scheduled even
    // when the change produced no other paint trigger.
    connect(m_scene, &QGraphicsScene::changed, this, [this](const QList<QRectF> &) {
        m_sceneDirty = true;
        update();
    });
    connect(m_scene, &QGraphicsScene::selectionChanged, this, [this]() {
        m_sceneDirty = true;
        update();
    });

    // ---- Overlay view: hidden child used for transform math + scene rendering ----
    // Kept hidden to suppress its own spontaneous paint events (we call render()
    // from paintEvent() ourselves).  QWidget::render() works on hidden widgets.
    m_overlayView = new OpenSWMMVisGraphicsView(m_scene, this);
    m_overlayView->setGeometry(rect());
    m_overlayView->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_overlayView->hide();

    // Transparent background so our raster buffer shows through when rendered
    m_overlayView->setBackgroundBrush(Qt::NoBrush);
    m_overlayView->viewport()->setAutoFillBackground(false);

    // Overlay view configuration
    m_overlayView->setFrameShape(QFrame::NoFrame);
    m_overlayView->setTransformationAnchor(QGraphicsView::NoAnchor);
    m_overlayView->setResizeAnchor(QGraphicsView::NoAnchor);
    m_overlayView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_overlayView->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_overlayView->setCacheMode(QGraphicsView::CacheNone);
    m_overlayView->setDragMode(QGraphicsView::NoDrag);
    m_overlayView->setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
    m_overlayView->setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing |
                                  QPainter::SmoothPixmapTransform);

    // Default Web Mercator canvas CRS (EPSG:3857) — matches CartoDB/OSM tile convention
    m_canvasSRS = SpatialReferenceSystem::fromAuthCode(QStringLiteral("EPSG"), 3857);
    m_ownsSRS = true;

    // Default extent: whole world in Web Mercator (meters)
    m_extent = MapExtent(-20037508.34, -20037508.34, 20037508.34, 20037508.34);

    // Seed the scene rect generously so early panning never hits a boundary.
    m_scene->setSceneRect(-40075016.68, -40075016.68, 80150033.36, 80150033.36);

    // Refresh timer coalesces multiple refresh() calls. 50 ms is the
    // tuned debounce — short enough that a selection update feels
    // responsive, long enough to absorb sustained activity (pan
    // deltas, hover-driven cursor refreshes). Phase A.4 explored 0 ms
    // and found no measurable selection-paint reduction (the dominant
    // paint trigger is mouse-move events post-selection, not the
    // synchronous signal cascade) — net result was higher per-paint
    // cost and no fewer paints. Keep at 50 ms; the real win for paint
    // reduction comes with Phase B (GL) + Phase C (tile cache).
    m_refreshTimer->setSingleShot(true);
    m_refreshTimer->setInterval(50);
    connect(m_refreshTimer, &QTimer::timeout, this, &MapCanvas::refreshLayerItems);
    m_flowTimer = new QTimer(this);
    m_flowTimer->setObjectName(QStringLiteral("flowAnimationTimer"));
    m_flowTimer->setInterval(16);
    m_flowTimer->setTimerType(Qt::PreciseTimer);
    connect(m_flowTimer, &QTimer::timeout, this, &MapCanvas::advanceFlowAnimation);

    applyExtentToOverlay();

    // ----- Phase B.RHI — QSG renderer infrastructure (currently inactive) ---
    // The QQuickWidget/Metal approach works on most platforms, but on macOS the
    // CAMetalLayer created for a native child QQuickWidget is always composited
    // opaquely on top of the parent's content by Core Animation — regardless of
    // setClearColor(Qt::transparent) or WA_TranslucentBackground — unless the
    // *window* itself opts into per-pixel alpha, which is not possible in an MDI
    // host without invasive window-flag changes.
    //
    // Consequence: the Metal layer covered the raster m_frameBuffer (basemap,
    // DTM, 2D mesh), and because m_glRenderingEnabled=true disabled the CPU
    // paint path in SWMMLayerItem::paint(), selection highlighting via yellow
    // brush also stopped working.
    //
    // Current state: m_glRenderingEnabled is set to false (see SWMMModelLayer
    // header), so all rendering goes through the QPainter / QGraphicsScene CPU
    // path.  The QQuickWidget is created but explicitly hidden so macOS never
    // promotes it to a native CAMetalLayer child.  The m_qsgRenderer pointer is
    // set for future use when a proper off-screen compositing path is available
    // (e.g. QQuickRenderControl + QOffscreenSurface → QImage → drawImage into
    // m_frameBuffer, bypassing the native-child compositing entirely).
    initializeLegacyRendering();

    // Scale bar appearance settings — child QObject so it's cleaned up with the canvas.
    m_scaleBarSettings = new ScaleBarSettings(this);
    connect(m_scaleBarSettings, &ScaleBarSettings::changed, this, qOverload<>(&MapCanvas::update));

    // Seed from persisted preferences and live-update whenever they change.
    syncScaleBarFromPreferences();
    connect(PreferencesManager::instance(), &PreferencesManager::preferenceChanged, this,
            [this](const QString &group, const QString &key) {
                if (group == QLatin1String("Decorations"))
                    syncScaleBarFromPreferences();
                else if (group == QLatin1String("Rendering") && key == QLatin1String("QsgEnabled"))
                    syncQsgRenderKindsFromPreferences();
                else if (group == QLatin1String("Rendering") &&
                         key == QLatin1String("QsgMeshEnabled")) {
                    // Mesh Tiled LOD P1.1 — which pipeline owns the mesh is
                    // recomputed per paint; invalidate the cached frame and
                    // repaint so the toggle takes effect immediately.
                    m_qsgFrameDirty = true;
                    m_qsgFrameCache = QImage();
                    update();
                }
            });
}

MapCanvas::~MapCanvas()
{
    // Layers outlive the canvas; no render worker may still be drawing them.
    waitForRenderWorkers();
    stopVisibleComposition();

    // Destroy the undo commands while this canvas is still whole. The stack is a
    // QObject child, so otherwise QWidget's destructor deletes it after this body,
    // when a command that inspects the canvas (RemoveLayerCommand frees a layer it
    // removed) would read destroyed members. Signals are blocked: listeners of
    // index/clean changes must not run against a closing window.
    m_undoStack->blockSignals(true);
    m_undoStack->clear();

    // Hand every layer its scene item back before m_scene (our child) is
    // destroyed and deletes those items itself.
    //
    // Layers are NOT owned by the canvas — nothing in the app deletes them, so
    // they routinely outlive the canvas they were added to. Their QGraphicsItem
    // pointers, however, are only valid while this scene lives. Skipping this
    // leaves every layer holding a freed item, and the next thing to touch it
    // writes through it: a repaint, an edit, a queued
    // setQsgOwnsRendering(false), or a 2D mesh's deferred scene-geometry build
    // completing after the project window closed (the last one is a hard crash
    // in QGraphicsItem::prepareGeometryChange, reproducible by tearing a window
    // down mid-load). depopulateScene() is exactly what takeLayer() calls, and
    // it nulls the layer's cached item.
    //
    // Signals are blocked first: depopulateScene() invalidates the scene, and
    // the QGraphicsScene::changed handler calls update() on this half-destroyed
    // widget. Nothing needs those notifications while the canvas is dying.
    if (m_scene) {
        m_scene->blockSignals(true);
        for (OpenSWMMVisLayer *layer : std::as_const(m_layers))
            if (layer && !layer->isRasterLayer())
                layer->depopulateScene(m_scene);
    }

    // The offscreen QSG widget is a top-level (parent = nullptr) so
    // QObject parent-child cleanup doesn't free it. Delete explicitly.
    if (m_qsgWidget)
        m_qsgWidget->deleteLater();

    if (m_ownsSRS)
        delete m_canvasSRS;
}

// ---------------------------------------------------------------------------
// Scene / overlay access
// ---------------------------------------------------------------------------

OpenSWMMVisScene *MapCanvas::mapScene() const
{
    return m_scene;
}
OpenSWMMVisGraphicsView *MapCanvas::overlayView() const
{
    return m_overlayView;
}

// ---------------------------------------------------------------------------
// CRS
// ---------------------------------------------------------------------------

SpatialReferenceSystem *MapCanvas::canvasSRS() const
{
    return m_canvasSRS;
}

// The four corners of \p e projected from \p from to \p to, as a bounding
// box. Invalid when either CRS is missing or the transform fails.
/**
 * @param[in] e Finite valid source bounds, transformed at four corners only.
 * @param[in] from Optional borrowed source CRS with OGR handle.
 * @param[in] to Optional borrowed destination CRS with OGR handle.
 * @return New bounds, or invalid for invalid extent/missing handles/transform construction or
 *   aggregate Transform failure. No edge densification or per-point finite checks. Owns/destroys
 *   temporary OGR transformation, source unchanged.
 */
static MapExtent transformExtentCorners(const MapExtent &e, const SpatialReferenceSystem *from,
                                        const SpatialReferenceSystem *to)
{
    if (!e.isValid() || !from || !to || !from->ogrSpatialReference() || !to->ogrSpatialReference())
        return {};
    // A local engineering CRS has no tie to the Earth: no transform to or
    // from it exists, and asking GDAL for one only logs an error.
    if (from->isLocal() || to->isLocal())
        return {};
    auto *xform =
        OGRCreateCoordinateTransformation(from->ogrSpatialReference(), to->ogrSpatialReference());
    if (!xform)
        return {};
    double xs[4] = {e.xMin(), e.xMax(), e.xMax(), e.xMin()};
    double ys[4] = {e.yMin(), e.yMin(), e.yMax(), e.yMax()};
    const bool ok = xform->Transform(4, xs, ys);
    OGRCoordinateTransformation::DestroyCT(xform);
    if (!ok)
        return {};
    double x0 = xs[0], x1 = xs[0], y0 = ys[0], y1 = ys[0];
    for (int i = 1; i < 4; ++i) {
        x0 = std::min(x0, xs[i]);
        x1 = std::max(x1, xs[i]);
        y0 = std::min(y0, ys[i]);
        y1 = std::max(y1, ys[i]);
    }
    return MapExtent(x0, y0, x1, y1);
}

void MapCanvas::applyCRSInternal(SpatialReferenceSystem *srs, bool ownsSRS)
{
    if (!srs || srs == m_canvasSRS)
        return;

    // The pointer test above never fires in practice: every caller passes a
    // freshly allocated SpatialReferenceSystem. Compare by VALUE too, or a
    // set-to-the-same-CRS discards the raster buffer and fans
    // onCanvasCRSChanged out to every layer — an O(N) rebuildSceneCoords and
    // LinkSpatialGrid::rebuild each time. Opening one model did this several
    // times over with an unchanged CRS.
    if (m_canvasSRS && m_canvasSRS->equals(*srs)) {
        // We were handed ownership; releasing here is what the non-skipped
        // path would have done to the previous object on the next call.
        if (ownsSRS)
            delete srs;
        return;
    }

    // The current view expressed in the incoming CRS — the fallback framing
    // when there is no data layer to fit (basemaps only). Computed before the
    // outgoing CRS object is released.
    const MapExtent carriedView = transformExtentCorners(m_extent, m_canvasSRS, srs);

    if (m_ownsSRS)
        delete m_canvasSRS;

    m_canvasSRS = srs;
    m_ownsSRS = ownsSRS;

    // Discard the raster buffer so stale tiles from the old CRS aren't shown
    // while the new render job is fetching tiles for the new CRS.
    cancelRenderJob();
    m_mapBuffer = QImage();
    m_sceneDirty = true; // P2 — scene geometry is CRS-dependent

    for (OpenSWMMVisLayer *layer : std::as_const(m_layers))
        layer->onCanvasCRSChanged(m_canvasSRS);

    // The old extent's numbers mean nothing in the new CRS — kept as-is the
    // map appears to vanish. Frame the data in its new location; with only
    // basemaps loaded, keep looking at the same place instead of zooming out
    // to the whole world. Never an undo step of its own: undo/redo of the CRS
    // change come back through here and refit the same way.
    bool haveData = false;
    for (const OpenSWMMVisLayer *layer : std::as_const(m_layers))
        if (!layer->isBasemapLayer() && layer->isVisible() &&
            layerExtentInCanvasCRS(layer).isValid()) {
            haveData = true;
            break;
        }
    if (haveData)
        zoomToFullExtent(/*pushUndo=*/false);
    else if (carriedView.isValid())
        setExtent(carriedView, /*pushUndo=*/false);

    emit canvasSRSChanged(m_canvasSRS);
    // Every cached frame (raster composite, CPU scene buffer, QSG frame) was
    // drawn in the old CRS.
    invalidate(Raster | Scene | Overlay, QStringLiteral("canvas-crs-changed"));
    refresh();
}

void MapCanvas::setCanvasSRS(SpatialReferenceSystem *srs, bool ownsSRS)
{
    if (!srs || srs == m_canvasSRS)
        return;

    QString oldCode = m_canvasSRS ? m_canvasSRS->toAuthority() : QString();
    QString newCode = srs->toAuthority();

    applyCRSInternal(srs, ownsSRS);

    // Only record undo for standard authority-code CRSes; "Local" has no roundtrip.
    // applyCRSInternal is called first so the CRS is already applied before push()
    // calls redo() — ChangeCRSCommand::redo() uses applyCRSInternal directly to
    // avoid this recursion path.
    if (!oldCode.isEmpty() && !newCode.isEmpty() && oldCode != QStringLiteral("Local") &&
        newCode != QStringLiteral("Local")) {
        m_undoStack->push(new ChangeCRSCommand(oldCode, newCode, this));
    }
}

bool MapCanvas::setCanvasSRSByCode(const QString &authName, int code)
{
    SpatialReferenceSystem *srs = SpatialReferenceSystem::fromAuthCode(authName, code);
    if (!srs)
        return false;

    setCanvasSRS(srs, /*ownsSRS=*/true);
    return true;
}

// ---------------------------------------------------------------------------
// Extent / view
// ---------------------------------------------------------------------------

MapExtent MapCanvas::extent() const
{
    return m_extent;
}

void MapCanvas::setExtent(const MapExtent &extent, bool pushUndo)
{
    MapExtent fitExtent = arCorrectedExtent(extent);
    // A request the aspect correction cannot make valid (a point, inverted or
    // non-finite) is refused: it used to become the extent and every later
    // division by its width/height went infinite.
    if (!fitExtent.isValid())
        return;
    m_requestedExtent = extent.isValid() ? extent : fitExtent;

    if (fitExtent == m_extent)
        return;

    if (pushUndo)
        m_undoStack->push(new PanZoomCommand(m_extent, fitExtent, this));

    m_extent = fitExtent;
    applyExtentToOverlay();

    emit extentChanged(m_extent);
    emit scaleChanged(scale());

    if (!m_isPanning)
        refresh();
}

void MapCanvas::zoomToFullExtent(bool pushUndo)
{
    MapExtent fe = fullExtent();
    if (!fe.isValid())
        return;

    // Add a small margin so features at the edge (outermost nodes, link
    // endpoints, subcatchment outlines) are not visually clipped against the
    // canvas border. A 1.08 multiplier adds 4% of the original span on each side.
    fe = fe.scaled(1.08);
    setExtent(fe, pushUndo);
    emit zoomFramed(fe);
}

bool MapCanvas::zoomToExtent(const MapExtent &bounds)
{
    if (!std::isfinite(bounds.xMin()) || !std::isfinite(bounds.yMin()) ||
        !std::isfinite(bounds.xMax()) || !std::isfinite(bounds.yMax()) ||
        bounds.xMin() > bounds.xMax() || bounds.yMin() > bounds.yMax())
        return false;
    double pointX = 100., pointY = 100.;
    if (m_canvasSRS && m_canvasSRS->isGeographic()) {
        const auto *reference = m_canvasSRS->ogrSpatialReference();
        const double radians = reference ? reference->GetAngularUnits() : 0.;
        if (std::isfinite(radians) && radians > 0.) {
            pointY = 100. / (6378137. * radians);
            pointX = pointY / std::max(.01, std::abs(std::cos(bounds.centerY() * radians)));
        }
    } else if (m_canvasSRS) {
        const double metres = m_canvasSRS->linearUnitsToMetres();
        if (std::isfinite(metres) && metres > 0.)
            pointX = pointY = 100. / metres;
    }
    const double padX = bounds.width() > 0. ? bounds.width() * .1 : pointX;
    const double padY = bounds.height() > 0. ? bounds.height() * .1 : pointY;
    const MapExtent framed(bounds.xMin() - padX, bounds.yMin() - padY,
                           bounds.xMax() + padX, bounds.yMax() + padY);
    if (!framed.isValid())
        return false;
    setExtent(framed);
    emit boundsFramed(bounds);
    return true;
}

bool MapCanvas::zoomToSelection(const OpenSWMMVisLayer *onlyLayer)
{
    MapExtent bounds;
    bool any = false;
    const auto include = [&](OpenSWMMVisLayer *source, const MapExtent &native) {
        const auto extent = extentInCanvasCRS(source, native);
        if (!std::isfinite(extent.xMin()) || !std::isfinite(extent.yMin()) ||
            !std::isfinite(extent.xMax()) || !std::isfinite(extent.yMax()) ||
            extent.xMin() > extent.xMax() || extent.yMin() > extent.yMax())
            return;
        bounds = any ? bounds.united(extent) : extent;
        any = true;
    };
    for (auto *layer : std::as_const(m_layers)) {
        if (!layer || (onlyLayer ? layer != onlyLayer : !layer->isVisible()))
            continue;
        if (auto *vector = qobject_cast<GISVectorLayer *>(layer)) {
            auto *source = vector->ogrLayer();
            if (!source)
                continue;
            for (auto fid : vector->selectedFeatureIds()) {
                auto *feature = source->GetFeature(fid);
                if (feature && feature->GetGeometryRef() && !feature->GetGeometryRef()->IsEmpty()) {
                    OGREnvelope envelope;
                    feature->GetGeometryRef()->getEnvelope(&envelope);
                    include(vector, MapExtent(envelope.MinX, envelope.MinY,
                                              envelope.MaxX, envelope.MaxY));
                }
                OGRFeature::DestroyFeature(feature);
            }
        } else if (auto *model = qobject_cast<SWMMModelLayer *>(layer)) {
            for (const auto &name : model->selectedElementNames())
                include(model, model->objectExtent(name));
        }
    }
    return any && zoomToExtent(bounds);
}

void MapCanvas::zoomIn(double factor)
{
    setExtent(m_extent.scaled(1.0 / factor));
}

void MapCanvas::zoomOut(double factor)
{
    setExtent(m_extent.scaled(factor));
}

void MapCanvas::pan(double dx, double dy)
{
    setExtent(m_extent.panned(dx, dy));
}

double MapCanvas::scale() const
{
    return scaleDenominator();
}

double MapCanvas::scaleDenominator() const
{
    if (width() <= 0 || !m_extent.isValid())
        return 1.0;

    // metresPerPixel() already handles CRS unit conversion (projected vs.
    // geographic).  Scale denominator N = ground_metres_per_pixel * pixels_per_metre_on_screen.
    const double mpp = metresPerPixel();
    if (mpp <= 0.0)
        return 1.0;

    // Prefer the actual screen DPI; fall back to 96 if the widget is not yet
    // parented to a window (e.g. during construction).  Matches QGIS, which
    // queries QGuiApplication::primaryScreen()->logicalDotsPerInchX().
    double dpi = 96.0;
    if (const QWindow *w = window() ? window()->windowHandle() : nullptr) {
        if (const QScreen *s = w->screen())
            dpi = s->logicalDotsPerInchX();
    } else if (const QScreen *s = QGuiApplication::primaryScreen()) {
        dpi = s->logicalDotsPerInchX();
    }
    if (dpi <= 0.0)
        dpi = 96.0;

    constexpr double metresPerInch = 0.0254;
    const double metresPerScreenPixel = metresPerInch / dpi;
    return mpp / metresPerScreenPixel;
}

void MapCanvas::setScaleDenominator(double denom)
{
    if (width() <= 0 || height() <= 0 || !m_extent.isValid() || denom <= 0.0)
        return;

    // Invert scaleDenominator(): given target N, work out the required
    // meters-per-pixel, then convert back to map-units-per-pixel using
    // the same CRS rules metresPerPixel() applied in the forward direction.
    double dpi = 96.0;
    if (const QWindow *w = window() ? window()->windowHandle() : nullptr) {
        if (const QScreen *s = w->screen())
            dpi = s->logicalDotsPerInchX();
    } else if (const QScreen *s = QGuiApplication::primaryScreen()) {
        dpi = s->logicalDotsPerInchX();
    }
    if (dpi <= 0.0)
        dpi = 96.0;

    constexpr double metresPerInch = 0.0254;
    const double metresPerScreenPixel = metresPerInch / dpi;
    const double targetMpp = denom * metresPerScreenPixel; // meters / pixel on the ground

    // meters → map units (inverse of the conversion inside metresPerPixel()).
    double mapUnitsPerPixel = targetMpp;
    if (m_canvasSRS) {
        if (m_canvasSRS->isProjected() || m_canvasSRS->isLocal()) {
            const double f = m_canvasSRS->linearUnitsToMetres();
            if (f > 0.0)
                mapUnitsPerPixel = targetMpp / f;
        } else if (m_canvasSRS->isGeographic()) {
            constexpr double R = 6378137.0;
            const double lat = qDegreesToRadians(m_extent.centerY());
            const double k = (M_PI / 180.0) * R * std::abs(std::cos(lat));
            if (k > 0.0)
                mapUnitsPerPixel = targetMpp / k;
        }
    }

    // Build a new extent of the same aspect ratio centered on the current center.
    const double cx = m_extent.centerX();
    const double cy = m_extent.centerY();
    const double halfW = mapUnitsPerPixel * width() * 0.5;
    const double halfH = mapUnitsPerPixel * height() * 0.5;

    setExtent(MapExtent(cx - halfW, cy - halfH, cx + halfW, cy + halfH));
}

// ---------------------------------------------------------------------------
// Layer management
// ---------------------------------------------------------------------------

const QList<OpenSWMMVisLayer *> &MapCanvas::layers() const
{
    return m_layers;
}

void MapCanvas::addLayer(OpenSWMMVisLayer *layer, bool pushUndo)
{
    // Slice LTR-2026-09-19 — keep the stack grouped by category (and honor
    // a saved project order) instead of always appending at the top. See
    // groupedInsertPosition().
    if (!layer)
        return;
    insertLayer(groupedInsertPosition(layer), layer, pushUndo);
}

void MapCanvas::insertLayer(int position, OpenSWMMVisLayer *layer, bool pushUndo)
{
    if (!layer)
        return;

    position = qBound(0, position, m_layers.count());

    // QUndoStack::push() invokes command->redo() automatically, and our
    // AddLayerCommand::redo() calls back into insertLayer(pos, layer, false).
    // So when pushUndo is true we ONLY push the command — performing the
    // insertion here too would add the layer twice. Caller-facing API stays
    // unchanged; this just routes the work through the command path.
    if (pushUndo && !layer->isTemporary()) {
        m_undoStack->push(new AddLayerCommand(layer, position, this));
        return;
    }

    m_layers.insert(position, layer);
    if (auto *series = qobject_cast<TimeSeriesLayer *>(layer))
        series->bindCanvas(this);

    connect(layer, &OpenSWMMVisLayer::repaintRequested, this, &MapCanvas::onLayerRepaintRequested);
    if (auto *flow = qobject_cast<SWMM2DResultsLayer *>(layer)) {
        disconnect(flow, &SWMM2DResultsLayer::flowStreaksChanged, this, nullptr);
        connect(flow, &SWMM2DResultsLayer::flowStreaksChanged, this, [this, flow] {
            if (!m_layers.contains(flow))
                return;
            if (!flow->qsgOwnsRendering())
                m_sceneDirty = true;
            // Phase-only presentation: no scene refresh, result read or fit.
            if (m_compositionActive && flow->qsgOwnsRendering())
                return;
            update();
        });
    }

    // On-the-fly reprojection: when a layer's OWN CRS changes (user
    // reassigned it because the .inp was missing a CRS, or picked a
    // new one in the layer-properties dialog), the layer→canvas
    // transform has to be rebuilt and the scene re-rendered. Reuse
    // the canvas-CRS change path — it already calls
    // `onCanvasCRSChanged` on the layer and triggers the right
    // transform + re-populate.
    //
    // Qt::UniqueConnection does NOT work with lambdas (Qt can't
    // compare functor identities). Disconnect any prior handler on
    // this specific layer/signal first, then connect exactly one
    // fresh lambda. Without this guard, re-inserting a layer or
    // rapid-fire insertLayer calls would stack dozens of handlers
    // and every srsChanged emission would trigger a populateScene
    // storm.
    QObject::disconnect(layer, &OpenSWMMVisLayer::srsChanged, this, nullptr);
    connect(layer, &OpenSWMMVisLayer::srsChanged, this, [this, layer](SpatialReferenceSystem *) {
        if (!m_layers.contains(layer))
            return;
        layer->onCanvasCRSChanged(m_canvasSRS);
        if (!layer->isRasterLayer())
            layer->refreshScene(m_scene, m_extent, m_canvasSRS);
        // Re-fit the view to the layer's reprojected extent so
        // the user actually sees the content — previously the
        // canvas kept its OLD extent (which was in the layer's
        // old CRS), making the network appear "to have
        // vanished" even though it rendered at the new
        // coordinates. Part of the CRS change, not an undo step.
        zoomToFullExtent(/*pushUndo=*/false);
        invalidate(Raster | Scene | Overlay, QStringLiteral("layer-srs-changed"));
    });

    updateLayerZValues();

    // CRITICAL ORDER: build the layer→canvas transform FIRST, then
    // populate. populateScene consumes m_transform when it walks features
    // and emits scene items in canvas-CRS coords; if onCanvasCRSChanged
    // ran AFTER populateScene, the first frame would render raw layer
    // coords (no transform) and the layer would appear off-screen — the
    // shapefile/raster "doesn't render" demo bug logged 2026-04-26.
    layer->onCanvasCRSChanged(m_canvasSRS);

    // Only vector (non-raster) layers populate the overlay scene.
    if (!layer->isRasterLayer())
        layer->populateScene(m_scene, m_extent, m_canvasSRS);

    // Slice LTR-2026-09-19 — a mid-stack insert of a VECTOR layer shifts
    // the z-value of every layer above it, but updateLayerZValues() only
    // updates the scalar; scene items keep the z they were populated with
    // (same reason moveLayer() repopulates). Rebuild just the vector layers
    // above the insertion point so the new layer really draws beneath
    // them. A raster insert needs none of this: rasters composite in their
    // own channel beneath the scene, and a uniform +1000 shift leaves the
    // vector layers' relative z untouched — which also keeps project load
    // (basemaps inserted under an already-populated model) cheap.
    if (!layer->isRasterLayer()) {
        for (int i = position + 1; i < m_layers.count(); ++i) {
            OpenSWMMVisLayer *above = m_layers.at(i);
            if (!above || above->isRasterLayer())
                continue;
            above->depopulateScene(m_scene);
            above->populateScene(m_scene, m_extent, m_canvasSRS);
        }
    }

    // §QSG-1 — seed the new layer's per-kind QSG scope from the
    // current Preferences mask so it lights up the GPU path
    // immediately if the user already opted in, instead of waiting
    // for the next preference change.
    if (qobject_cast<SWMMModelLayer *>(layer))
        syncQsgRenderKindsFromPreferences();

    wireSelectionBeaconTo(layer);

    emit layerAdded(layer);
    // Trigger a full render cycle so the new layer is fetched and composited
    // immediately, without waiting for the user to pan or zoom.
    invalidate(Raster | Scene | Overlay, QStringLiteral("layer-added"));
}

OpenSWMMVisLayer *MapCanvas::takeLayer(int index, bool pushUndo)
{
    if (index < 0 || index >= m_layers.count())
        return nullptr;

    // Same pattern as insertLayer: when pushUndo is true, route through the
    // undo command so QUndoStack::push() → RemoveLayerCommand::redo() does
    // the actual removal exactly once via takeLayer(index, false).
    if (pushUndo && !m_layers.at(index)->isTemporary()) {
        OpenSWMMVisLayer *layer = m_layers.at(index);
        m_undoStack->push(new RemoveLayerCommand(layer, index, this));
        return layer; // command's redo() has already removed it
    }

    stopVisibleComposition();
    // Render workers draw raster layers off the GUI thread and outlive a
    // canceled job; the caller may delete this layer as soon as it returns.
    const bool raster = m_layers.at(index)->isRasterLayer();
    if (raster)
        waitForRenderWorkers();
    OpenSWMMVisLayer *layer = m_layers.takeAt(index);
    if (auto *series = qobject_cast<TimeSeriesLayer *>(layer))
        series->bindCanvas(nullptr);

    disconnect(layer, &OpenSWMMVisLayer::repaintRequested, this,
               &MapCanvas::onLayerRepaintRequested);

    // VS.8 — a removed 2D results layer must fall back to CPU painting (it
    // may be re-hosted on a canvas without the QSG path) and the cached
    // pointer must not dangle.
    if (auto *r2d = qobject_cast<SWMM2DResultsLayer *>(layer)) {
        r2d->setQsgOwnsRendering(false);
        if (m_qsgCached2DLayer == r2d) {
            m_qsgCached2DLayer = nullptr;
            m_qsgFrameDirty = true;
        }
        if (m_qsg2DRenderer)
            m_qsg2DRenderer->setLayer(nullptr);
    }

    // Mesh Tiled LOD P1.1 — same fallback for a removed terrain mesh layer.
    if (auto *m2d = qobject_cast<SWMM2DMeshLayer *>(layer)) {
        m2d->setQsgOwnsRendering(false);
        if (m_qsgCachedMeshLayer == m2d) {
            m_qsgCachedMeshLayer = nullptr;
            m_qsgFrameDirty = true;
        }
        if (m_qsgMeshRenderer)
            m_qsgMeshRenderer->setLayer(nullptr);
    }

    if (!layer->isRasterLayer())
        layer->depopulateScene(m_scene);

    updateLayerZValues();

    emit layerRemoved(layer);
    if (raster) // the canceled render still showed it; redraw without it
        invalidate(Raster, QStringLiteral("layer-removed"));
    update();
    return layer;
}

void MapCanvas::moveLayer(int fromIndex, int toIndex, bool pushUndo)
{
    if (fromIndex == toIndex)
        return;
    if (fromIndex < 0 || fromIndex >= m_layers.count())
        return;
    if (toIndex < 0 || toIndex >= m_layers.count())
        return;

    // Same pattern as insertLayer / takeLayer: route through the undo
    // command so the work happens exactly once via redo() on push.
    if (pushUndo && !m_layers.at(fromIndex)->isTemporary()) {
        m_undoStack->push(new MoveLayerCommand(fromIndex, toIndex, this));
        return;
    }

    m_layers.move(fromIndex, toIndex);
    updateLayerZValues();

    // updateLayerZValues only mutates the layer's `m_layerZValue`
    // scalar — existing scene items keep the z-values they were
    // assigned at populateScene time. Rebuild every vector layer so
    // visible stacking order matches the new model order immediately,
    // without waiting for some other event to trigger a repaint. The
    // raster channel is invalidated so cached tiles don't linger on
    // top of what used to be below them.
    for (OpenSWMMVisLayer *l : std::as_const(m_layers)) {
        if (l->isRasterLayer())
            continue;
        l->depopulateScene(m_scene);
        l->populateScene(m_scene, m_extent, m_canvasSRS);
    }
    invalidate(Raster | Scene | Overlay, QStringLiteral("layer-order-changed"));

    emit layerOrderChanged();
    update();
}

void MapCanvas::reorderLayers(const QList<OpenSWMMVisLayer *> &newOrder, bool pushUndo)
{
    if (newOrder.count() != m_layers.count())
        return;

    if (pushUndo) {
        // ReorderLayersCommand skips its FIRST redo ("already applied by
        // caller" — the convention it shares with ReorderCategoriesCommand
        // and ReorderObjectsCommand), so the new order has to be applied
        // here before the command is pushed. Pushing without applying made
        // every first reorder a silent no-op.
        const QList<OpenSWMMVisLayer *> oldOrder = m_layers;
        reorderLayers(newOrder, /*pushUndo=*/false);
        m_undoStack->push(new ReorderLayersCommand(oldOrder, newOrder, this));
        return;
    }

    m_layers = newOrder;
    updateLayerZValues();

    for (OpenSWMMVisLayer *l : std::as_const(m_layers)) {
        if (l->isRasterLayer())
            continue;
        l->depopulateScene(m_scene);
        l->populateScene(m_scene, m_extent, m_canvasSRS);
    }
    invalidate(Raster | Scene | Overlay, QStringLiteral("layer-order-changed"));

    emit layerOrderChanged();
    update();
}

int MapCanvas::layerCount() const
{
    return m_layers.count();
}

// ---------------------------------------------------------------------------
// Layer-group order + grouped insert — Slice LTR-2026-09-19
// ---------------------------------------------------------------------------

QVector<int> MapCanvas::layerGroupOrder() const
{
    if (!m_layerGroupOrder.isEmpty())
        return m_layerGroupOrder;
    QVector<int> def;
    def.reserve(openswmmvis::ui::CatCount);
    for (int id : openswmmvis::ui::kDefaultCategoryDisplayOrder)
        def.append(id);
    return def;
}

void MapCanvas::setLayerGroupOrder(const QVector<int> &order)
{
    using openswmmvis::ui::CatCount;
    // Preserve old sidecars when new categories are appended. Invalid/duplicate
    // known identities still reject the request; unknown future groups are ignored.
    QVector<int> normalized;
    QSet<int> seen;
    for (int id : order) {
        if (id < 0 || seen.contains(id))
            return;
        seen.insert(id);
        if (id < CatCount)
            normalized.append(id);
    }
    for (int id = 0; id < openswmmvis::ui::CatTimeSeries; ++id)
        if (!seen.contains(id)) return; // A complete legacy permutation is required.
    for (int id : openswmmvis::ui::kDefaultCategoryDisplayOrder)
        if (!seen.contains(id))
            normalized.append(id);
    m_layerGroupOrder = normalized;
}

QString MapCanvas::layerOrderKey(const OpenSWMMVisLayer *layer)
{
    if (!layer)
        return {};
    if (auto *series = qobject_cast<const TimeSeriesLayer *>(layer))
        return QStringLiteral("timeseries|") + series->layerId();
    // Review G-01 — the layers a model builds (its labels and backdrop) have one stable key: the
    // backdrop's source is an in-memory copy and either may be renamed after the order applies.
    QString section = layer->property("modelSection").toString();
    if (auto *text = qobject_cast<const OpenSWMMVisAnnotationLayer *>(layer); text && section.isEmpty())
        section = text->modelSection();
    if (!section.isEmpty())
        return QStringLiteral("model|") + section;
    return QString::number(int(layer->layerType())) + QLatin1Char('|') +
           layer->sourceDescription() + QLatin1Char('|') + layer->name();
}

void MapCanvas::setPendingLayerOrder(const QStringList &keysBottomToTop)
{
    m_pendingLayerOrder = keysBottomToTop;
    if (m_pendingLayerOrder.isEmpty() || m_layers.count() < 2)
        return;

    // Layers already on the stack (the model layer, a mesh auto-loaded from
    // the .inp) were inserted before the saved order was known. When every
    // one of them is named by the saved order, re-sort them now so later
    // arrivals slot in against a correctly ordered base.
    QList<OpenSWMMVisLayer *> sorted = m_layers;
    for (OpenSWMMVisLayer *l : std::as_const(sorted))
        if (m_pendingLayerOrder.indexOf(layerOrderKey(l)) < 0)
            return;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [this](OpenSWMMVisLayer *a, OpenSWMMVisLayer *b) {
                         return m_pendingLayerOrder.indexOf(layerOrderKey(a)) <
                                m_pendingLayerOrder.indexOf(layerOrderKey(b));
                     });
    if (sorted != m_layers)
        reorderLayers(sorted, /*pushUndo=*/false);
}

QStringList MapCanvas::pendingLayerOrder() const
{
    return m_pendingLayerOrder;
}

int MapCanvas::groupedInsertPosition(const OpenSWMMVisLayer *layer) const
{
    using openswmmvis::ui::categoryForLayerType;
    if (!layer)
        return m_layers.count();

    // 1. Saved project order wins: land directly above the highest present
    //    layer that the saved list ranks below this one. Layers arrive in
    //    arbitrary (async) sequence during load, and this rule converges on
    //    the saved order whatever the arrival sequence.
    if (!m_pendingLayerOrder.isEmpty()) {
        const int rank = m_pendingLayerOrder.indexOf(layerOrderKey(layer));
        if (rank >= 0) {
            int pos = 0;
            for (int i = 0; i < m_layers.count(); ++i) {
                const int r = m_pendingLayerOrder.indexOf(layerOrderKey(m_layers.at(i)));
                if (r >= 0 && r < rank)
                    pos = i + 1;
            }
            return pos;
        }
    }

    // 2. Same category already present: top of that group.
    const int cat = categoryForLayerType(int(layer->layerType()));
    auto catOf = [](const OpenSWMMVisLayer *l) {
        return int(categoryForLayerType(int(l->layerType())));
    };
    int topOfGroup = -1;
    for (int i = 0; i < m_layers.count(); ++i)
        if (m_layers.at(i) && catOf(m_layers.at(i)) == cat)
            topOfGroup = i;
    if (topOfGroup >= 0)
        return topOfGroup + 1;

    // 3. First layer of its category: slot it by the group order — just
    //    below the nearest non-empty group listed above it, else just above
    //    the nearest non-empty group listed below it, else top of stack.
    const QVector<int> order = layerGroupOrder();
    const int gi = order.indexOf(cat);
    if (gi < 0)
        return m_layers.count();
    for (int j = gi - 1; j >= 0; --j) {
        for (int i = 0; i < m_layers.count(); ++i)
            if (m_layers.at(i) && catOf(m_layers.at(i)) == order[j])
                return i; // below that group's bottom
    }
    for (int j = gi + 1; j < order.size(); ++j) {
        int top = -1;
        for (int i = 0; i < m_layers.count(); ++i)
            if (m_layers.at(i) && catOf(m_layers.at(i)) == order[j])
                top = i;
        if (top >= 0)
            return top + 1; // above that group's top
    }
    return m_layers.count();
}

bool MapCanvas::moveSublayer(OpenSWMMVisLayer *host, int from, int to, bool pushUndo)
{
    if (!host || !m_layers.contains(host) || from == to)
        return false;
    auto *sh = dynamic_cast<OpenSWMM::Render::ISublayerHost *>(host);
    if (!sh)
        return false;
    const int n = sh->sublayers().size();
    if (from < 0 || from >= n || to < 0 || to >= n)
        return false;

    if (pushUndo) {
        m_undoStack->push(new MoveSublayerCommand(host, from, to, this));
        return true;
    }

    if (!sh->moveSublayer(from, to))
        return false;
    emit sublayerOrderChanged(host);
    return true;
}

OpenSWMMVisLayer *MapCanvas::layerAt(int index) const
{
    return (index >= 0 && index < m_layers.count()) ? m_layers.at(index) : nullptr;
}

/**
 * @brief Reproject finite ordered bounds without rejecting a point or line.
 * @param[in] layer Optional borrowed source whose CRS defines the coordinates.
 * @param[in] canvasSRS Optional borrowed canvas CRS.
 * @param[in] nativeExtent Explicit Y-up source bounds.
 * @return Raw bounds for unavailable/equal CRS or malformed input; nonfinite bounds for a
 * failed transformation. Successful four-corner bounds may remain degenerate until framed.
 */
static MapExtent transformExtent(const OpenSWMMVisLayer *layer,
                                 const SpatialReferenceSystem *canvasSRS,
                                 const MapExtent &nativeExtent)
{
    if (!layer || !std::isfinite(nativeExtent.xMin()) || !std::isfinite(nativeExtent.yMin()) ||
        !std::isfinite(nativeExtent.xMax()) || !std::isfinite(nativeExtent.yMax()) ||
        nativeExtent.xMin() > nativeExtent.xMax() || nativeExtent.yMin() > nativeExtent.yMax())
        return nativeExtent;
    auto *lsrs = layer->srs();
    if (!lsrs || !canvasSRS || !lsrs->ogrSpatialReference() || !canvasSRS->ogrSpatialReference())
        return nativeExtent;
    if (lsrs->ogrSpatialReference()->IsSame(canvasSRS->ogrSpatialReference()))
        return nativeExtent;

    const double missing = std::numeric_limits<double>::quiet_NaN();
    auto *xform = OGRCreateCoordinateTransformation(lsrs->ogrSpatialReference(),
                                                    canvasSRS->ogrSpatialReference());
    if (!xform)
        return MapExtent(missing, missing, missing, missing);

    double xs[4] = {nativeExtent.xMin(), nativeExtent.xMax(), nativeExtent.xMax(),
                    nativeExtent.xMin()};
    double ys[4] = {nativeExtent.yMin(), nativeExtent.yMin(), nativeExtent.yMax(),
                    nativeExtent.yMax()};
    const bool transformed = xform->Transform(4, xs, ys);
    OGRCoordinateTransformation::DestroyCT(xform);
    if (!transformed)
        return MapExtent(missing, missing, missing, missing);

    double x0 = xs[0], x1 = xs[0], y0 = ys[0], y1 = ys[0];
    for (int i = 0; i < 4; ++i) {
        if (!std::isfinite(xs[i]) || !std::isfinite(ys[i]))
            return MapExtent(missing, missing, missing, missing);
        x0 = std::min(x0, xs[i]);
        x1 = std::max(x1, xs[i]);
        y0 = std::min(y0, ys[i]);
        y1 = std::max(y1, ys[i]);
    }
    return MapExtent(x0, y0, x1, y1);
}

MapExtent MapCanvas::extentInCanvasCRS(const OpenSWMMVisLayer *layer,
                                       const MapExtent &nativeExtent) const
{
    return transformExtent(layer, m_canvasSRS, nativeExtent);
}

MapExtent MapCanvas::layerExtentInCanvasCRS(const OpenSWMMVisLayer *layer) const
{
    if (!layer)
        return {};
    return extentInCanvasCRS(layer, layer->extent());
}

MapExtent MapCanvas::fullExtent() const
{
    // Zoom to Full Extent zooms to the union of data layers.
    //
    // World-spanning basemap layers (XYZ tile providers, world-coverage WMS)
    // return isBasemapLayer() == true and are excluded — including them would
    // always drag the extent back to global scale even on a small local model.
    // Bounded raster layers (DTM, local WMS/WMTS with a defined footprint)
    // return isBasemapLayer() == false and ARE included alongside vector layers.
    //
    // Each layer's native-CRS extent is reprojected into canvas CRS via
    // layerExtentInCanvasCRS() so UTM-based layers and WGS-84-based layers
    // all contribute correctly to the union.
    MapExtent full;
    auto accumulate = [&](const OpenSWMMVisLayer *layer) {
        const MapExtent e = layerExtentInCanvasCRS(layer);
        if (!e.isValid())
            return;
        full = full.isValid() ? full.united(e) : e;
    };

    for (const OpenSWMMVisLayer *layer : m_layers) {
        if (layer->isBasemapLayer())
            continue; // world-spanning — skip
        if (layer->isVisible())
            accumulate(layer);
    }
    // Fallback: if no bounded layers produced a valid union (e.g. all layers
    // are basemaps), include everything so the button always does something.
    if (!full.isValid()) {
        for (const OpenSWMMVisLayer *layer : m_layers)
            if (layer->isVisible())
                accumulate(layer);
    }
    return full;
}

// ---------------------------------------------------------------------------
// Tool management
// ---------------------------------------------------------------------------

OpenSWMMVisMapTool *MapCanvas::activeTool() const
{
    return m_activeTool;
}

void MapCanvas::setActiveTool(OpenSWMMVisMapTool *tool)
{
    if (m_activeTool == tool)
        return;

    if (m_activeTool)
        m_activeTool->deactivate();

    m_activeTool = tool;

    if (m_activeTool) {
        m_activeTool->activate();
        setCursor(m_activeTool->cursor());
    } else {
        setCursor(Qt::ArrowCursor);
    }

    emit activeToolChanged(m_activeTool);
}

void MapCanvas::setMeshProfileOverlay(MeshProfileOverlay *overlay)
{
    if (m_meshProfileOverlay == overlay)
        return;
    m_meshProfileOverlay = overlay;
    invalidate(Overlay, QStringLiteral("mesh-profile-overlay-bind"));
}

void MapCanvas::wireSelectionBeaconTo(OpenSWMMVisLayer *layer)
{
    if (!layer || m_beaconWiredLayers.contains(layer))
        return;

    // These connections only ever CLEAR. A beacon is raised explicitly by
    // whoever made a non-spatial selection (flashSelection); any subsequent
    // selection from another source — a click on the map, say — supersedes
    // it, and leaving the old ring standing would point at the wrong thing.
    if (auto *sl = qobject_cast<SWMMModelLayer *>(layer)) {
        m_beaconWiredLayers.insert(sl);
        connect(sl, &SWMMModelLayer::selectionChanged, this,
                [this](const QStringList &) { clearSelectionBeacon(); });
    } else if (auto *ml = qobject_cast<SWMM2DMeshLayer *>(layer)) {
        // A 2D mesh has no selectionChanged — the highlight setters only ask
        // for a repaint, which is far too broad to hang this on. Remeshing
        // invalidates held indices, so that is the one case worth clearing.
        m_beaconWiredLayers.insert(ml);
        connect(ml, &SWMM2DMeshLayer::selectionInvalidated, this,
                [this]() { clearSelectionBeacon(); });
    } else {
        return;
    }

    connect(layer, &QObject::destroyed, this, [this](QObject *o) {
        m_beaconWiredLayers.remove(o);
        clearSelectionBeacon();
    });
}

/*! Appends beacon anchors for a 2D mesh layer's highlighted vertices, edges
 *  and cells, in SCENE coords. Cells and edges anchor at their centroid /
 *  midpoint so the ring marks the element rather than one of its corners. */
void MapCanvas::appendMeshSelectionAnchors(SWMM2DMeshLayer *ml, QVector<QPointF> &anchors) const
{
    if (!ml)
        return;
    const mesh::MeshResult &m = ml->mesh();
    const int nv = int(m.vertices.size());
    const int nt = int(m.triangles.size());
    const auto vtx = [&](int i) { return m.vertices[size_t(i)].xy; };
    const auto push = [&anchors](const QPointF &mapPt) {
        anchors.push_back(QPointF(mapPt.x(), -mapPt.y())); // → scene coords
    };

    for (int v : ml->highlightedVertices())
        if (v >= 0 && v < nv)
            push(vtx(v));

    for (int flat : ml->highlightedEdges()) {
        const int t = mesh::slotCell(flat), e = mesh::slotLocal(flat);
        if (t < 0 || t >= nt)
            continue;
        const mesh::MeshTriangle &tri = m.triangles[size_t(t)];
        if (e >= tri.vertexCount())
            continue;
        // Same endpoint convention as every other edge consumer
        // (mesh::edgeEndpoints: edge k = v[(k+1)%nv], v[(k+2)%nv]).
        int a = -1, b = -1;
        mesh::edgeEndpoints(tri, e, a, b);
        if (a < 0 || a >= nv || b < 0 || b >= nv)
            continue;
        push((vtx(a) + vtx(b)) / 2.0);
    }

    for (int t : ml->highlightedTriangles()) {
        if (t < 0 || t >= nt)
            continue;
        const mesh::MeshTriangle &tri = m.triangles[size_t(t)];
        const int nvc = tri.vertexCount();
        bool valid = true;
        for (int k = 0; k < nvc; ++k)
            if (tri.vertex(k) < 0 || tri.vertex(k) >= nv) {
                valid = false;
                break;
            }
        if (!valid)
            continue;
        push(mesh::cellGeom(m.vertices, tri).centroid);
    }
}

void MapCanvas::clearSelectionBeacon()
{
    if (m_selectionBeacon && !m_selectionBeacon->isEmpty())
        m_selectionBeacon->setAnchors({});
}

void MapCanvas::flashSelection()
{
    if (!m_selectionBeacon)
        return;
    const QVector<QPointF> anchors = resolveSelectionAnchors();
    // Color follows the configured selection pen so the beacon reads as
    // part of the selection, not a separate decoration.
    const QColor accent =
        PreferencesManager::instance()->selectionPen(QStringLiteral("node")).color();
    if (accent.isValid())
        m_selectionBeacon->setColor(accent);
    // setAnchors restarts the flash — that is the point of the call.
    m_selectionBeacon->setAnchors(anchors);
}

QVector<QPointF> MapCanvas::resolveSelectionAnchors() const
{
    // Anchor each selected element at the center of its own extent — the
    // same (layer-CRS) source "Zoom to Selection" unions, so the beacon and
    // that action can never disagree about where the selection is.
    QVector<QPointF> anchors;
    for (OpenSWMMVisLayer *l : std::as_const(m_layers)) {
        if (!l || !l->isVisible())
            continue;
        if (auto *ml = qobject_cast<SWMM2DMeshLayer *>(l)) {
            appendMeshSelectionAnchors(ml, anchors);
            if (anchors.size() >= SelectionBeacon::kMaxBeacons + 1)
                break;
            continue;
        }
        if (auto *gl = qobject_cast<GISVectorLayer *>(l)) {
            // Items are already scene-space, so NO y-negation here (the
            // SWMM branch below negates because it starts from map coords).
            for (const QPointF &c : gl->selectedFeatureAnchors()) {
                anchors.push_back(c);
                if (anchors.size() >= SelectionBeacon::kMaxBeacons + 1)
                    break;
            }
            if (anchors.size() >= SelectionBeacon::kMaxBeacons + 1)
                break;
            continue;
        }
        auto *sl = qobject_cast<SWMMModelLayer *>(l);
        if (!sl)
            continue;
        const QStringList names = sl->selectedElementNames();
        for (const QString &name : names) {
            const MapExtent e = sl->objectExtent(name);
            // Finite-only, NOT isValid(): a node's extent is the degenerate
            // point {x, y, x, y}, and isValid() demands xMin < xMax strictly,
            // so testing it here skipped every node while links and polygons
            // (which have real spans) came through. objectExtent() signals
            // "unknown" with a NaN sentinel, which is what to test for —
            // the same check Zoom to Selection makes.
            if (!std::isfinite(e.xMin()) || !std::isfinite(e.yMin()) || !std::isfinite(e.xMax()) ||
                !std::isfinite(e.yMax()))
                continue;
            // SCENE coords, matching the other overlays: scene y is -mapY
            // (ProfilePathOverlay::toScene). The paint lambda negates y once
            // more on its way to toPixelCoords, so handing it raw map coords
            // mirrors the beacon about the x-axis — which puts it off-screen
            // for any projected CRS and drew nothing at all.
            anchors.push_back(QPointF((e.xMin() + e.xMax()) * 0.5, -(e.yMin() + e.yMax()) * 0.5));
            // Cheap cap: past this the overlay aggregates anyway, and
            // objectExtent() is a per-name lookup we needn't keep paying.
            if (anchors.size() >= SelectionBeacon::kMaxBeacons + 1)
                break;
        }
        if (anchors.size() >= SelectionBeacon::kMaxBeacons + 1)
            break;
    }
    return anchors;
}

void MapCanvas::setProfilePathOverlay(ProfilePathOverlay *overlay)
{
    if (m_profilePathOverlay == overlay)
        return;
    m_profilePathOverlay = overlay;
    invalidate(Overlay, QStringLiteral("profile-path-overlay-bind"));
}

void MapCanvas::addOverlay(MapOverlay *overlay)
{
    if (!overlay || std::find(m_overlays.begin(), m_overlays.end(), overlay) != m_overlays.end())
        return;
    m_overlays.push_back(overlay);
    invalidate(Overlay, QStringLiteral("overlay-add"));
}

void MapCanvas::removeOverlay(MapOverlay *overlay)
{
    const auto it = std::find(m_overlays.begin(), m_overlays.end(), overlay);
    if (it == m_overlays.end())
        return;
    m_overlays.erase(it);
    invalidate(Overlay, QStringLiteral("overlay-remove"));
}

// ---------------------------------------------------------------------------
// Undo stack
// ---------------------------------------------------------------------------

MapUndoStack *MapCanvas::undoStack() const
{
    return m_undoStack;
}

void MapCanvas::setControlsArea(const QRect &area)
{
    if (area == m_controlsArea)
        return;
    m_controlsArea = area;
    emit controlsAreaChanged();
}

QWidget *MapCanvas::surfaceWidget() const
{
    return const_cast<MapCanvas *>(this);
}

MapSurfaceNotifier *MapCanvas::notifier() const
{
    return m_surfaceNotifier;
}

int MapCanvas::maxUndoCount() const
{
    return m_undoStack->maxUndoCount();
}

void MapCanvas::setMaxUndoCount(int count)
{
    m_undoStack->setMaxUndoCount(count);
    emit maxUndoCountChanged(count);
}

// ---------------------------------------------------------------------------
// Decorations
// ---------------------------------------------------------------------------

bool MapCanvas::showScaleBar() const
{
    return m_showScaleBar;
}

void MapCanvas::setShowScaleBar(bool show)
{
    if (m_showScaleBar != show) {
        m_showScaleBar = show;
        emit showScaleBarChanged(show);
        update();
    }
}

ScaleBarSettings *MapCanvas::scaleBarSettings() const
{
    return m_scaleBarSettings;
}

void MapCanvas::setDecorationMargins(const QMargins &margins)
{
    if (margins == m_decorationMargins)
        return;
    m_decorationMargins = margins;
    update();
    emit decorationMarginsChanged();
}

void MapCanvas::syncScaleBarFromPreferences()
{
    auto *p = PreferencesManager::instance();
    QPen pen(p->scaleBarPenColor(), p->scaleBarPenWidth(),
             static_cast<Qt::PenStyle>(p->scaleBarPenStyle()));
    m_scaleBarSettings->setPen(pen);
    m_scaleBarSettings->setFont(QFont(p->scaleBarFontFamily(), p->scaleBarFontSize()));
    m_scaleBarSettings->setUnits(static_cast<ScaleBarSettings::Units>(p->scaleBarUnits()));
    m_scaleBarSettings->setPosition(static_cast<ScaleBarSettings::Position>(p->scaleBarPosition()));
    m_scaleBarSettings->setMaxBarLength(p->scaleBarMaxBarLength());
    m_scaleBarSettings->setLabelDecimals(p->scaleBarLabelDecimals());
    m_scaleBarSettings->setCompactNotation(p->scaleBarCompactNotation());
}

quint64 MapCanvas::qsgContentRevision() const
{
    // Plain sum: each counter is monotonic, so the sum is monotonic and any
    // single renderer's bump changes it. Exact attribution is not needed —
    // the canvas grabs all three into one framebuffer.
    quint64 rev = 0;
    if (m_qsgRenderer)
        rev += m_qsgRenderer->contentRevision();
    if (m_qsg2DRenderer)
        rev += m_qsg2DRenderer->contentRevision();
    if (m_qsgMeshRenderer)
        rev += m_qsgMeshRenderer->contentRevision();
    return rev;
}

void MapCanvas::syncQsgRenderKindsFromPreferences()
{
    // §QSG-4 — translate the single Preferences toggle into a full
    // QsgKinds bitmap and push it onto every SWMMModelLayer the
    // canvas knows about. New layers added later pick the same
    // mask up through this helper (called from insertLayer too).
    // When the toggle is OFF, the mask is QsgNone — the CPU
    // SWMMLayerItem path draws every kind as before.
    const auto *p = PreferencesManager::instance();
    const SWMMModelLayer::QsgKinds mask =
        p->qsgRenderEnabled() && !m_resultsRequireOrderedScene
            ? SWMMModelLayer::QsgKinds(SWMMModelLayer::QsgNodes | SWMMModelLayer::QsgLinks |
                                       SWMMModelLayer::QsgCatch | SWMMModelLayer::QsgGages)
            : SWMMModelLayer::QsgKinds(SWMMModelLayer::QsgNone);
    for (OpenSWMMVisLayer *layer : std::as_const(m_layers))
        if (auto *sl = qobject_cast<SWMMModelLayer *>(layer))
            sl->setQsgRenderKinds(mask);
    // The toggle flips which pipeline owns the visible glyphs. Invalidate the
    // cached QSG framebuffer and force the overlay renderer to rebuild its
    // geometry, otherwise re-enabling the GPU path composites a stale/empty
    // frame: setLayer() no-ops on the unchanged layer, and a self-render while
    // the overlay was off may already have consumed m_contentDirty against
    // empty (un-owned) geometry — the "glyphs vanish after toggling back" bug.
    m_qsgFrameDirty = true;
    m_qsgFrameCache = QImage();
    if (m_qsgRenderer)
        m_qsgRenderer->forceRebuild();
    if (m_qsg2DRenderer)
        m_qsg2DRenderer->forceRebuild();
    // Always schedule a repaint — the toggle changes which pipeline
    // owns the visible glyphs, so even with no QSG kinds active the
    // CPU path needs to repaint its node branch.
    update();
}

bool MapCanvas::showCoordinates() const
{
    return m_showCoords;
}

void MapCanvas::setShowCoordinates(bool show)
{
    if (m_showCoords != show) {
        m_showCoords = show;
        emit showCoordinatesChanged(show);
        update();
    }
}

void MapCanvas::setTerrainElevation(const std::optional<double> &z)
{
    if (m_terrainZ == z)
        return;
    m_terrainZ = z;
    update(); // repaint so the terrain label appears/disappears immediately
}

void MapCanvas::setTerrainUnit(const QString &unit)
{
    if (m_terrainUnit == unit)
        return;
    m_terrainUnit = unit;
    if (m_terrainZ.has_value())
        update();
}

QColor MapCanvas::backgroundColor() const
{
    return m_bgColor;
}

void MapCanvas::setBackgroundColor(const QColor &color)
{
    if (m_bgColor != color) {
        m_bgColor = color;
        // Do NOT propagate to m_qsgWidget->setClearColor() here.  The QSG
        // widget's clear color must stay Qt::transparent so that the raster
        // basemap and QGraphicsScene items (2D mesh, etc.) rendered into
        // m_frameBuffer are visible through the QSG overlay.  Setting the
        // clear color to any opaque value covers m_frameBuffer entirely,
        // making the basemap and mesh invisible.  The background color is
        // already applied to m_frameBuffer in paintEvent() via fillRect().
        emit backgroundColorChanged(color);
        update();
    }
}

// ---------------------------------------------------------------------------
// Coordinate conversion
// ---------------------------------------------------------------------------

void MapCanvas::toMapCoords(int px, int py, double &mapX, double &mapY) const
{
    if (!m_extent.isValid() || width() <= 0 || height() <= 0) {
        mapX = mapY = 0.0;
        return;
    }

    double sx = m_extent.width() / width();
    double sy = m_extent.height() / height();

    mapX = m_extent.xMin() + px * sx;
    mapY = m_extent.yMax() - py * sy; // Y increases upward
}

void MapCanvas::toPixelCoords(double mapX, double mapY, int &px, int &py) const
{
    if (!m_extent.isValid() || width() <= 0 || height() <= 0) {
        px = py = 0;
        return;
    }

    double sx = width() / m_extent.width();
    double sy = height() / m_extent.height();

    px = static_cast<int>((mapX - m_extent.xMin()) * sx);
    py = static_cast<int>((m_extent.yMax() - mapY) * sy);
}

// ---------------------------------------------------------------------------
// Refresh — Phase 0.9 per-channel invalidation
// ---------------------------------------------------------------------------

namespace
{

/**
 * @return Cached first-call integer SWMMVIS_LOG_REDRAW!=0; absent/invalid/zero disabled. No
 *   repeated environment lookup or mutation.
 */
bool redrawLogEnabled()
{
    // Resolve once per process — env-var lookup is not free, but this gates
    // every redraw so we want it cheap. qEnvironmentVariableIntValue returns
    // 0 when unset, which means logging stays off by default.
    static const bool kEnabled = qEnvironmentVariableIntValue("SWMMVIS_LOG_REDRAW") != 0;
    return kEnabled;
}

/**
 * @param[in] c Dirty-channel mask, unknown bits ignored.
 * @return Raster|Scene|Overlay|Extent names in fixed order, or (none) when no recognized bit. Pure
 *   diagnostic formatting, no redraw action.
 */
QString channelsToString(MapCanvas::DirtyChannels c)
{
    QStringList parts;
    if (c & MapCanvas::Raster)
        parts << QStringLiteral("Raster");
    if (c & MapCanvas::Scene)
        parts << QStringLiteral("Scene");
    if (c & MapCanvas::Overlay)
        parts << QStringLiteral("Overlay");
    if (c & MapCanvas::Extent)
        parts << QStringLiteral("Extent");
    return parts.isEmpty() ? QStringLiteral("(none)") : parts.join(QLatin1Char('|'));
}

} // anonymous

void MapCanvas::invalidate(DirtyChannels channels, const QString &reason)
{
    if (channels == NoChannel)
        return;

    if (redrawLogEnabled()) {
        qDebug().noquote() << QStringLiteral("[redraw:invalidate] %1  reason=%2")
                                  .arg(channelsToString(channels))
                                  .arg(reason.isEmpty() ? QStringLiteral("(unspecified)") : reason);
    }

    m_pendingChannels |= channels;
    if (!reason.isEmpty())
        m_pendingReason = reason;

    if (m_suspendDepth > 0)
        return; // batched — fire on resume()

    // Lazy-init per-channel timers. Created at-need so MapCanvas instances
    // that never call invalidate() pay no cost.
    if (!m_rasterTimer) {
        m_rasterTimer = new QTimer(this);
        m_rasterTimer->setSingleShot(true);
        m_rasterTimer->setInterval(150); // tile reload is expensive
        connect(m_rasterTimer, &QTimer::timeout, this, &MapCanvas::fireRasterChannel);
    }
    if (!m_sceneTimer) {
        m_sceneTimer = new QTimer(this);
        m_sceneTimer->setSingleShot(true);
        m_sceneTimer->setInterval(50); // vector items are cheap
        connect(m_sceneTimer, &QTimer::timeout, this, &MapCanvas::fireSceneChannel);
    }

    // Overlay / Extent fire immediately — no debounce.
    if (m_pendingChannels & Overlay) {
        m_pendingChannels &= ~Overlay;
        update(); // QWidget repaint of widget-coord decorations
        if (redrawLogEnabled())
            qDebug().noquote()
                << QStringLiteral("[redraw:fire] Overlay  reason=%1").arg(m_pendingReason);
    }
    if (m_pendingChannels & Extent) {
        m_pendingChannels &= ~Extent;
        applyExtentToOverlay();
        emit extentChanged(m_extent);
        emit scaleChanged(scale());
        if (redrawLogEnabled())
            qDebug().noquote()
                << QStringLiteral("[redraw:fire] Extent  reason=%1").arg(m_pendingReason);
    }

    if ((m_pendingChannels & Raster) && !m_rasterTimer->isActive())
        m_rasterTimer->start();
    if ((m_pendingChannels & Scene) && !m_sceneTimer->isActive())
        m_sceneTimer->start();
}

void MapCanvas::suspendRefresh()
{
    ++m_suspendDepth;
    if (redrawLogEnabled())
        qDebug().noquote() << QStringLiteral("[redraw:suspend] depth=%1").arg(m_suspendDepth);
}

void MapCanvas::resumeRefresh()
{
    if (m_suspendDepth <= 0)
        return;
    --m_suspendDepth;
    if (redrawLogEnabled())
        qDebug().noquote() << QStringLiteral("[redraw:resume] depth=%1 pending=%2")
                                  .arg(m_suspendDepth)
                                  .arg(channelsToString(m_pendingChannels));
    if (m_suspendDepth == 0 && m_pendingChannels != NoChannel) {
        // Re-emit through invalidate() so the immediate-channel paths
        // (Overlay/Extent) and the timer-armed paths (Raster/Scene) fire.
        const DirtyChannels pending = m_pendingChannels;
        m_pendingChannels = NoChannel; // avoid double-OR on re-entry
        invalidate(pending, m_pendingReason + QStringLiteral(" (resume)"));
    }
}

void MapCanvas::fireRasterChannel()
{
    if (!(m_pendingChannels & Raster))
        return;
    m_pendingChannels &= ~Raster;
    if (redrawLogEnabled())
        qDebug().noquote()
            << QStringLiteral("[redraw:fire] Raster  reason=%1").arg(m_pendingReason);
    // Raster channel = re-warm caches + start a new background composite job.
    int vpW = width(), vpH = height();
    QSize vpSize(vpW, vpH);
    for (OpenSWMMVisLayer *layer : std::as_const(m_layers)) {
        if (!layer->isRasterLayer() || !layer->isVisible())
            continue;
        layer->setViewportSize(vpW, vpH);
        layer->fetchCache(m_extent, vpSize, m_canvasSRS);
    }
    startRenderJob();
}

void MapCanvas::fireSceneChannel()
{
    if (!(m_pendingChannels & Scene))
        return;
    if (redrawLogEnabled())
        qDebug().noquote() << QStringLiteral("[redraw:fire] Scene  reason=%1").arg(m_pendingReason);
    // Gesture in progress — keep the pending bit and re-arm, so the request
    // survives to be served when the gesture ends. Clearing it before this
    // guard (as this function used to) dropped the invalidation outright:
    // nothing re-set the bit, and the only recovery was the extent-keyed
    // cache miss a pan/zoom happens to produce.
    if (m_isPanning || m_isZooming) {
        if (m_sceneTimer && !m_sceneTimer->isActive())
            m_sceneTimer->start();
        return;
    }
    m_pendingChannels &= ~Scene;
    int vpW = width(), vpH = height();
    for (OpenSWMMVisLayer *layer : std::as_const(m_layers)) {
        if (layer->isRasterLayer())
            continue; // handled by raster channel
        layer->setViewportSize(vpW, vpH);
        if (!layer->isVisible()) {
            layer->depopulateScene(m_scene);
            continue;
        }
        layer->refreshScene(m_scene, m_extent, m_canvasSRS);
    }
    m_sceneDirty = true; // P2 — the sweep may have mutated scene items
    // The Scene channel means "layer content changed". When the QSG overlay
    // owns some of that content — which it always does in a 2D project, where
    // paintEvent force-promotes the 1D network onto the GPU path so it
    // composites above the mesh — the cached framebuffer is part of the scene
    // and must be regrabbed too. Without this, invalidate(Scene) refreshed the
    // CPU scene buffer while the QSG frame kept compositing stale content
    // until an extent change happened to trip the cache: the "have to zoom in
    // and out before it appears" bug. Costs nothing when no QSG kind is owned
    // — paintEvent's qsgActive guard skips the grab entirely in that case.
    m_qsgFrameDirty = true;
    update();
    // No extra m_qsgWidget->update() needed: paintEvent() now drives the QSG
    // render synchronously via repaint() + grabFramebuffer(), so any dirty
    // updatePaintNode() state is picked up on the very next canvas repaint.
}

// ---------------------------------------------------------------------------
// renderSceneBuffer — rasterize the vector QGraphicsScene into m_sceneBuffer
// ---------------------------------------------------------------------------
//
// QGIS-style cache for the vector overlay (2D mesh, GIS vectors, annotations).
// Called from paintEvent on every non-gesture paint: it renders the scene live
// into m_sceneBuffer (so selection / profile / hover stay immediate) and the
// caller blits it 1:1. The same buffer is then blitted with a stale-buffer
// transform during an active pan/zoom gesture, so QGraphicsScene::render() —
// which paints the full mesh — does not run on every gesture frame (same
// approach as m_mapBuffer for raster layers).
void MapCanvas::renderSceneBuffer()
{
    if (!m_scene || !m_extent.isValid() || width() <= 0 || height() <= 0)
        return;

    const qreal dpr = devicePixelRatioF();
    const QSize devSize(qRound(width() * dpr), qRound(height() * dpr));
    if (m_sceneBuffer.size() != devSize || !qFuzzyCompare(m_sceneBuffer.devicePixelRatio(), dpr)) {
        m_sceneBuffer = QImage(devSize, QImage::Format_ARGB32_Premultiplied);
        m_sceneBuffer.setDevicePixelRatio(dpr);
    }
    m_sceneBuffer.fill(Qt::transparent);

    QPainter sp(&m_sceneBuffer);
    sp.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing |
                      QPainter::SmoothPixmapTransform);
    const QRectF targetRect(0, 0, width(), height());
    const QRectF sourceRect(m_extent.xMin(), -m_extent.yMax(), m_extent.width(), m_extent.height());
    m_scene->render(&sp, targetRect, sourceRect, Qt::IgnoreAspectRatio);
    sp.end();

    m_sceneBufferExtent = m_extent;
    m_sceneDirty = false; // cache is current for this extent (see paintEvent)
}

// ---------------------------------------------------------------------------
// Legacy refresh API — preserved verbatim so existing callers don't change
// behavior. Callers should migrate to invalidate(channels) over time.
// ---------------------------------------------------------------------------

QPixmap MapCanvas::captureMap(QString *error)
{
    // Dynamic property marking a child widget as map chrome to leave out of the capture
    // (MapToolsOverlay::kExcludeFromCaptureProperty).
    static constexpr const char *kExcludeFromCapture = "excludeFromMapCapture";
    if (error)
        error->clear();
    const QRectF view(m_extent.xMin(), -m_extent.yMax(), m_extent.width(), m_extent.height());
    if (!view.isValid() || width() <= 0 || height() <= 0) {
        if (error)
            *error = tr("The map has no valid view to capture.");
        return {};
    }
    refreshLayerItems();
    // Freeze the published frame and animation phase by dispatching only
    // worker-watcher events, never the application event loop. An older
    // contour job can finish first, followed by the requested capture frame.
    for (int pass = 0; pass < 3; ++pass) {
        for (auto *layer : std::as_const(m_layers)) {
            auto *flow = qobject_cast<SWMM2DResultsLayer *>(layer);
            if (flow && !flow->prepareFlowStreaksForCapture(view, width() / view.width())) {
                if (error)
                    *error = flow->flowStreakStatus();
                return {};
            }
        }
        m_sceneDirty = true;
        m_qsgFrameDirty = true;
        QPixmap image;
        // Controls floating on the map (the Map tools bar) or on the 3D view over it are not part
        // of the picture.
        QList<QWidget *> hidden;
        const auto boxes = findChildren<QWidget *>();
        for (QWidget *box : boxes) {
            if (box->isVisibleTo(this) && box->property(kExcludeFromCapture).toBool()) {
                box->hide();
                hidden.append(box);
            }
        }
        if (renderVisibleComposition()) {
            m_compositionWidget->repaint();
            QImage frame = m_compositionWidget->grabFramebuffer();
            frame.setDevicePixelRatio(devicePixelRatioF());
            image = QPixmap::fromImage(frame);
            ++m_compositionStats.captureReadbacks;
            // The GPU frame holds only the map. Draw the boxes floating on it (legend,
            // date/time) as grab() does below, without their widget backgrounds.
            QPainter painter(&image);
            for (QObject *child : children()) {
                auto *box = qobject_cast<QWidget *>(child);
                if (box && box != m_compositionWidget && !box->isWindow() &&
                    box->isVisibleTo(this))
                    box->render(&painter, box->pos(), QRegion(),
                                QWidget::RenderFlags(QWidget::DrawChildren));
            }
        } else {
            image = grab();
        }
        for (QWidget *box : std::as_const(hidden))
            box->show();
        bool ready = true;
        for (auto *layer : std::as_const(m_layers)) {
            auto *flow = qobject_cast<SWMM2DResultsLayer *>(layer);
            if (!flow || !flow->flowStreaksEnabled() || !view.intersects(flow->m_sceneBBox))
                continue;
            // A continuous worker can be catching up while a complete frame
            // for this water surface is already available. Capture that
            // immutable publication instead of requiring the worker to idle.
            if (!flow->flowParticles(view, width() / view.width(), flow->frameRevision()))
                ready = false;
            auto *renderer = m_qsg2DRenderer;
            if (m_compositionActive) {
                renderer = nullptr;
                for (const auto &entry : m_compositionEntries)
                    if (entry->layer == flow)
                        renderer = entry->results;
            }
            if (flow->qsgOwnsRendering() && renderer &&
                (!renderer->captureReady() ||
                 renderer->displayedFrameRevision() != flow->frameRevision()))
                ready = false;
        }
        if (ready)
            return image;
        if (m_compositionActive) {
            for (const auto &entry : m_compositionEntries)
                if (entry->results)
                    entry->results->finishPendingCapture();
        } else if (m_qsg2DRenderer)
            m_qsg2DRenderer->finishPendingCapture();
    }
    if (error)
        *error = tr("The flow display is still preparing. Please retry the capture.");
    return {};
}

void MapCanvas::selectOverlayStyle(QObject *style, const QString &title)
{
    emit overlayStyleSelected(style, title);
}

void MapCanvas::refresh()
{
    if (!m_refreshTimer->isActive())
        m_refreshTimer->start();
}

void MapCanvas::refreshLayerItems()
{
    if (m_isPanning || m_isZooming)
        return;

    // End-of-gesture trigger for the QSG framebuffer regrab. During pan
    // and zoom, paintEvent uses a stale-buffer transform on the cached
    // QSG frame (drawImage with translated/scaled dstRect) instead of
    // re-running the synchronous repaint + grabFramebuffer pair, which
    // is the most expensive single call in paintEvent on large models.
    // When the gesture ends, refresh() fires this slot via the 50 ms
    // debounce timer; if the viewport has drifted from the cached
    // extent, mark the cache dirty so the next paint grabs a fresh
    // frame at the current extent. Basemap-tile-arrived refreshes do
    // NOT drift the extent, so they correctly skip the regrab.
    if (m_qsgCachedExtent.isValid() && m_extent != m_qsgCachedExtent)
        m_qsgFrameDirty = true;

    int vpW = width();
    int vpH = height();
    const QSize vpSize(vpW, vpH);

    // Update viewport size for all layers
    for (OpenSWMMVisLayer *layer : std::as_const(m_layers))
        layer->setViewportSize(vpW, vpH);

    // Process each layer by type:
    //   Raster layers -> trigger tile/data fetch so the cache is warm when the
    //                    background MapRenderJob calls render().
    //   Vector layers -> refresh their QGraphicsItems in the overlay scene.
    for (OpenSWMMVisLayer *layer : std::as_const(m_layers)) {
        if (layer->isRasterLayer()) {
            if (layer->isVisible())
                layer->fetchCache(m_extent, vpSize, m_canvasSRS);
            continue;
        }

        if (!layer->isVisible()) {
            layer->depopulateScene(m_scene);
            continue;
        }
        layer->refreshScene(m_scene, m_extent, m_canvasSRS);
    }

    // Vector items were updated — trigger an immediate repaint so they appear
    // even before the async raster render job completes.
    m_sceneDirty = true; // P2 — the sweep may have mutated scene items
    update();

    // Start a background render job to composite raster layers into m_mapBuffer
    startRenderJob();
}

// ---------------------------------------------------------------------------
// Render job management
// ---------------------------------------------------------------------------

void MapCanvas::startRenderJob()
{
    cancelRenderJob();

    // Collect only visible raster layers in bottom-to-top order
    QList<OpenSWMMVisLayer *> rasterLayers;
    for (OpenSWMMVisLayer *layer : std::as_const(m_layers)) {
        if (layer->isRasterLayer() && layer->isVisible())
            rasterLayers.append(layer);
    }

    const qreal dpr = devicePixelRatioF();

    if (rasterLayers.isEmpty()) {
        // Both presentation paths already clear to the background color.
        // An empty raster stack needs no full-screen image or GPU upload.
        m_mapBuffer = {};
        m_mapBufferExtent = {};
        update();
        return;
    }

    // QGIS-style: do NOT discard the existing buffer when a new render job
    // starts. The stale buffer keeps showing under the in-flight scene-overlay
    // render until onRenderJobFinished() swaps in the fresh tiles, eliminating
    // the brief blank/background-color flash that otherwise occurs every
    // time the canvas refreshes (resize, pan end, zoom end, basemap toggle).

    m_renderJob =
        new MapRenderJob(rasterLayers, m_extent, size(), dpr, m_canvasSRS, m_bgColor, this);

    // Snapshot the extent we're rendering — when the result arrives this
    // becomes m_mapBufferExtent so paintEvent can position a stale buffer
    // correctly during subsequent pan/zoom before a new render finishes.
    m_pendingRenderExtent = m_extent;

    connect(m_renderJob, &MapRenderJob::finished, this, &MapCanvas::onRenderJobFinished);

    m_renderJob->start();
}

void MapCanvas::cancelRenderJob()
{
    if (m_renderJob) {
        m_renderJob->cancel();
        // The job will still deliver finished() — disconnect to ignore it.
        disconnect(m_renderJob, &MapRenderJob::finished, this, &MapCanvas::onRenderJobFinished);
        // The worker keeps calling into its raster layers after the job is
        // gone; remember it so a layer removal can wait (waitForRenderWorkers).
        m_detachedRenderWorkers.removeIf([](const QFuture<void> &f) { return f.isFinished(); });
        if (const QFuture<void> worker = m_renderJob->workerFuture();
            worker.isValid() && !worker.isFinished())
            m_detachedRenderWorkers.append(worker);
        // deleteLater is safe here: MapRenderJob::start() captures all worker
        // state by value into the lambda and uses a shared_ptr cancel flag
        // and QPointer for the finished-emit callback. The worker is fully
        // independent of the job's lifetime, so destroying the job now does
        // NOT race the worker's reads. No GUI-thread block during pan/zoom.
        m_renderJob->deleteLater();
        m_renderJob = nullptr;
    }
}

void MapCanvas::waitForRenderWorkers()
{
    cancelRenderJob();
    for (QFuture<void> &worker : m_detachedRenderWorkers)
        worker.waitForFinished(); // canceled: stops after the layer it is drawing
    m_detachedRenderWorkers.clear();
}

void MapCanvas::onRenderJobFinished(QImage result)
{
    if (m_renderJob)
        m_renderJob->deleteLater();
    m_renderJob = nullptr;
    m_mapBuffer = result;
    m_mapBufferExtent = m_pendingRenderExtent; // record what extent this buffer covers
    update();
}

// ---------------------------------------------------------------------------
// paintEvent — composites raster buffer + tool overlay + decorations
// ---------------------------------------------------------------------------

void MapCanvas::initializeLegacyRendering()
{
    if (m_qsgWidget)
        return;
    // QSG render widget is TOP-LEVEL + WA_DontShowOnScreen. As a
    // hidden child of MapCanvas the QQuickWindow's render loop is
    // gated by visibility — grabFramebuffer() returns blank pixels —
    // and the new per-kind CPU bypass (SWMMLayerItem skips kinds
    // QSG owns) then leaves the canvas empty of SWMM elements.
    // Top-level + WA_DontShowOnScreen keeps the FBO render pipeline
    // alive without ever showing a native window. Screen + DPR are
    // explicitly synced to MapCanvas in showEvent() so the grabbed
    // framebuffer composites at the same device resolution as the
    // basemap and other CPU layers (otherwise on Retina the overlay
    // renders at DPR=1 and appears half-resolution / offset).
    m_qsgWidget = new QQuickWidget(nullptr);
    m_qsgWidget->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_qsgWidget->setAttribute(Qt::WA_DontShowOnScreen);
    // WA_DontShowOnScreen keeps it off screen but it is still a *logically
    // visible* top-level with WA_QuitOnClose (default true), so
    // QApplicationPrivate::shouldQuit() counts it as a primary window and
    // lastWindowClosed never fires after the main window closes — the app
    // lingers in the Dock with no windows. Opt it out of the quit check.
    m_qsgWidget->setAttribute(Qt::WA_QuitOnClose, false);
    m_qsgWidget->resize(1, 1); // first paint assigns the actual canvas size
    m_qsgWidget->setClearColor(Qt::transparent);
    m_qsgWidget->setResizeMode(QQuickWidget::SizeRootObjectToView);
    // Force MSAA on the QQuickWidget's offscreen FBO. main.cpp already
    // puts samples=4 on QSurfaceFormat::defaultFormat for the main
    // window, but QQuickWidget can construct its private FBO/RHI
    // target with samples=0 unless told otherwise — that's why the
    // SWMM overlay's lines/glyph silhouettes were aliased even with
    // MSAA "enabled" globally. setting it on the widget itself before
    // setSource() is the path that actually reaches the RHI render
    // target.
    {
        QSurfaceFormat fmt = m_qsgWidget->format();
        if (fmt.samples() < 4)
            fmt.setSamples(4);
        m_qsgWidget->setFormat(fmt);
    }
    m_qsgWidget->setSource(QUrl(QStringLiteral("qrc:/openswmm/qml/swmmlayer.qml")));
    if (m_qsgWidget->status() != QQuickWidget::Ready) {
        qWarning() << "[MapCanvas] QML status:" << m_qsgWidget->status();
        for (const QQmlError &err : m_qsgWidget->errors())
            qWarning() << "[MapCanvas]  QML error:" << err.toString();
    }
    // VS.8 + Mesh Tiled LOD P1.1 — the QML root is a plain Item stacking the
    // terrain-mesh renderer (bottom), the 2D-results renderer (middle) and
    // the 1D network renderer (top); locate all three by objectName.
    if (QQuickItem *qmlRoot = m_qsgWidget->rootObject()) {
        m_qsgRenderer = qmlRoot->findChild<SWMMLayerQSGRenderer *>(QStringLiteral("swmmRenderer"));
        m_qsg2DRenderer =
            qmlRoot->findChild<SWMM2DResultsQSGRenderer *>(QStringLiteral("results2dRenderer"));
        m_qsgMeshRenderer =
            qmlRoot->findChild<SWMM2DMeshQSGRenderer *>(QStringLiteral("mesh2dRenderer"));
    }
    if (!m_qsgRenderer)
        qWarning() << "[MapCanvas] failed to obtain SWMMLayerQSGRenderer "
                      "from the QML scene — got"
                   << m_qsgWidget->rootObject();
    if (!m_qsg2DRenderer)
        qWarning() << "[MapCanvas] failed to obtain SWMM2DResultsQSGRenderer "
                      "from the QML scene";
    if (!m_qsgMeshRenderer)
        qWarning() << "[MapCanvas] failed to obtain SWMM2DMeshQSGRenderer "
                      "from the QML scene";
    if (m_qsg2DRenderer) {
        // QSG-2D-1M Phase 7 — an async contour job finished: the offscreen
        // QSG widget now holds fresher bands/isolines than the cached
        // framebuffer, so force a regrab on the next paint.
        connect(m_qsg2DRenderer, &SWMM2DResultsQSGRenderer::contentReady, this, [this]() {
            m_qsgFrameDirty = true;
            update();
        });
    }
    m_qsgWidget->show();

    if (auto *handle = m_qsgWidget->windowHandle())
        handle->setScreen(screen());
    m_qsgFrameDirty = true;
}

void MapCanvas::initializeVisibleComposition()
{
    m_compositionCreationPending = false;
    if (m_compositionWidget)
        return;
    m_compositionWidget = new MapCompositionSurface(this);
    m_compositionWidget->setObjectName(QStringLiteral("flowMapComposition"));
    m_compositionWidget->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_compositionWidget->setAttribute(Qt::WA_OpaquePaintEvent);
    m_compositionWidget->setFocusPolicy(Qt::NoFocus);
    m_compositionWidget->setSource(QUrl(QStringLiteral("qrc:/openswmm/qml/mapcomposition.qml")));
    connect(m_compositionWidget->quickWindow(), &QQuickWindow::sceneGraphError, this,
            [this](QQuickWindow::SceneGraphError, const QString &message) {
                qWarning() << "[MapCanvas] visible composition unavailable:" << message;
                m_compositionFailed = true;
                stopVisibleComposition();
                update();
            });
    auto *root = m_compositionWidget->rootObject();
    if (root) {
        m_rasterTexture = new MapTextureItem(root);
        m_rasterTexture->setZ(-2);
        m_sceneTexture = new MapTextureItem(root);
        m_sceneTexture->setZ(-1);
        m_foregroundTexture = new MapTextureItem(root);
    }
    const auto timing = m_compositionTiming;
    auto *window = m_compositionWidget->quickWindow();
    // Record emission time, including if the backend emits from its render
    // thread. GUI event-queue delays must not become display-cadence samples.
    connect(
        window, &QQuickWindow::afterRendering, window, [timing] { timing->record(false); },
        Qt::DirectConnection);
    connect(
        window, &QQuickWindow::frameSwapped, window, [timing] { timing->record(true); },
        Qt::DirectConnection);
    if (m_compositionWidget->nativeSurface()) {
        // Follow native presentation opportunities. Queue back to the GUI
        // thread, outside scene-graph rendering; the timer still starts and
        // recovers animation when no native frame is available.
        connect(
            window, &QQuickWindow::frameSwapped, this,
            [this] {
                if (m_compositionActive && m_flowTimer->isActive())
                    advanceFlowAnimation();
            },
            Qt::QueuedConnection);
    }
    m_compositionWidget->hide();
}

MapCanvas::CompositionStats MapCanvas::compositionStats() const
{
    auto stats = m_compositionStats;
    stats.active = m_compositionActive;
    stats.nativeSurface = m_compositionWidget && m_compositionWidget->nativeSurface();
    {
        QMutexLocker lock(&m_compositionTiming->mutex);
        stats.renderedFrames = m_compositionTiming->frames;
        stats.renderIntervalsMs = m_compositionTiming->renders;
        stats.swapIntervalsMs = m_compositionTiming->swaps;
    }
    stats.textureUploads += (m_rasterTexture ? m_rasterTexture->uploads : 0) +
                            (m_sceneTexture ? m_sceneTexture->uploads : 0) +
                            (m_foregroundTexture ? m_foregroundTexture->uploads : 0);
    for (const auto &entry : m_compositionEntries)
        stats.textureUploads += entry->scene->uploads + entry->mask->uploads;
    return stats;
}

void MapCanvas::update()
{
    QWidget::update();
    if (!m_compositionActive || m_compositionSyncPending)
        return;
    m_compositionSyncPending = true;
    QTimer::singleShot(0, this, [this] {
        m_compositionSyncPending = false;
        if (!m_compositionActive)
            return;
        if (!renderVisibleComposition())
            QWidget::update();
        updateFlowAnimationTimer();
    });
}

void MapCanvas::stopVisibleComposition()
{
    if (!m_compositionActive)
        return;
    m_compositionActive = false;
    m_compositionTiming->setActive(false);
    m_compositionWidget->hide();
    for (const auto &entry : m_compositionEntries) {
        entry->detach();
        m_compositionStats.textureUploads += entry->scene->uploads + entry->mask->uploads;
    }
    m_compositionEntries.clear();
    for (auto *layer : std::as_const(m_layers)) {
        if (auto *results = qobject_cast<SWMM2DResultsLayer *>(layer))
            results->setQsgOwnsRendering(false);
        if (auto *mesh = qobject_cast<SWMM2DMeshLayer *>(layer))
            mesh->setQsgOwnsRendering(false);
    }
    m_qsg1DForced = false;
    syncQsgRenderKindsFromPreferences();
    m_sceneDirty = true;
    m_qsgFrameDirty = true;
    m_qsgFrameCache = {};
}

bool MapCanvas::renderVisibleComposition()
{
    m_compositionOrderedFallback = false;
    QList<OpenSWMMVisLayer *> nativeLayers;
    bool hasNativeResults = false;
    int resultCount = 0, meshCount = 0, networkCount = 0;
    bool nativeBelow = false;
    const bool supported = !m_compositionFailed && isVisible() && !window()->isMinimized() &&
                           m_extent.isValid() && width() > 0 && height() > 0 &&
                           QGuiApplication::platformName() != QLatin1String("offscreen") &&
                           QGuiApplication::platformName() != QLatin1String("minimal") &&
                           qEnvironmentVariable("QT_QUICK_BACKEND") != QLatin1String("software") &&
                           qEnvironmentVariable("OPENSWMM_FLOW_COMPOSITION") != QLatin1String("0");
    for (auto *layer : std::as_const(m_layers)) {
        if (!layer->isVisible() || layer->opacity() <= 0)
            continue;
        if (auto *results = qobject_cast<SWMM2DResultsLayer *>(layer)) {
            // Water and particles share one visible surface. Keeping that
            // surface when motion is off avoids allocating a second map
            // rendering pipeline when the user enables Flow Streaks.
            if (results->source())
                for (auto *sub : results->sublayers())
                    hasNativeResults |= sub->isVisible() && sub->opacity() > 0;
            m_compositionOrderedFallback |= ++resultCount > 1 || layer->maskSpec().enabled;
            nativeLayers.append(layer);
        } else if (qobject_cast<SWMMModelLayer *>(layer)) {
            m_compositionOrderedFallback |= ++networkCount > 1 || layer->maskSpec().enabled;
            nativeLayers.append(layer);
        } else if (qobject_cast<SWMM2DMeshLayer *>(layer) &&
                   PreferencesManager::instance()->qsgMeshRenderEnabled() &&
                   qEnvironmentVariable("OPENSWMM_QSG_MESH") != QLatin1String("0")) {
            m_compositionOrderedFallback |= ++meshCount > 1 || layer->maskSpec().enabled;
            nativeLayers.append(layer);
        }
        if (nativeLayers.contains(layer))
            nativeBelow = true;
        else if (nativeBelow && !layer->isRasterLayer() &&
                 !qobject_cast<OpenSWMMVisAnnotationLayer *>(layer))
            m_compositionOrderedFallback = true;
    }
    if (!hasNativeResults)
        m_compositionOrderedFallback = false;
    if (!supported || !hasNativeResults) {
        stopVisibleComposition();
        return false;
    }

    if (!m_compositionWidget) {
        // Adding the first render-to-texture child can recreate the top-level
        // backing-store manager. Schedule that change outside paintEvent.
        if (!m_compositionCreationPending) {
            m_compositionCreationPending = true;
            QTimer::singleShot(0, this, [this] {
                initializeVisibleComposition();
                update();
            });
        }
        return false;
    }
    if (!m_compositionWidget->ready())
        return false;

    if (!m_compositionActive) {
        // Resources remain owned by the window that created them.
        if (m_qsgRenderer)
            m_qsgRenderer->setLayer(nullptr);
        if (m_qsg2DRenderer)
            m_qsg2DRenderer->setLayer(nullptr);
        if (m_qsgMeshRenderer)
            m_qsgMeshRenderer->setLayer(nullptr);
        // The visible surface replaces the legacy offscreen window. Keeping
        // both windows' MSAA targets resident doubles the map's graphics
        // memory at high pixel density. Fallback recreates its window on demand.
        if (m_qsgWidget)
            m_qsgWidget->deleteLater();
        m_qsgWidget = nullptr;
        m_qsgRenderer = nullptr;
        m_qsg2DRenderer = nullptr;
        m_qsgMeshRenderer = nullptr;
        m_qsgFrameCache = {};
        m_compositionActive = true;
        m_sceneDirty = true;
        m_compositionTiming->setActive(true);
    }
    bool layoutChanged = nativeLayers.size() != int(m_compositionEntries.size());
    if (!layoutChanged)
        for (int i = 0; i < nativeLayers.size(); ++i)
            layoutChanged |= m_compositionEntries[size_t(i)]->layer != nativeLayers[i];
    if (layoutChanged) {
        for (const auto &entry : m_compositionEntries) {
            entry->detach();
            m_compositionStats.textureUploads += entry->scene->uploads + entry->mask->uploads;
        }
        m_compositionEntries.clear();
        auto *root = m_compositionWidget->rootObject();
        QQmlComponent component(m_compositionWidget->engine(),
                                QUrl(QStringLiteral("qrc:/openswmm/qml/mapcompositionlayer.qml")));
        for (auto *layer : nativeLayers) {
            auto entry = std::make_unique<MapCompositionEntry>();
            entry->layer = layer;
            entry->group = qobject_cast<QQuickItem *>(component.create());
            if (!entry->group) {
                qWarning() << "[MapCanvas] composition layer unavailable:" << component.errors();
                m_compositionFailed = true;
                stopVisibleComposition();
                return false;
            }
            entry->group->setParent(root);
            entry->group->setParentItem(root);
            auto *content = entry->group->property("contentItem").value<QQuickItem *>();
            auto *staticContent = entry->group->property("staticItem").value<QQuickItem *>();
            entry->mask = new MapTextureItem(entry->group);
            entry->group->setProperty("maskItem", QVariant::fromValue<QQuickItem *>(entry->mask));
            entry->scene = new MapTextureItem(root);
            if (qobject_cast<SWMM2DResultsLayer *>(layer)) {
                entry->results = new SWMM2DResultsQSGRenderer(staticContent);
                entry->results->setProperty("canvasDevicePixelRatio", 1.0);
                entry->particles = new MapFlowParticleItem(content);
                entry->particles->setZ(1);
                entry->particleParent = content;
            } else if (qobject_cast<SWMM2DMeshLayer *>(layer)) {
                entry->mesh = new SWMM2DMeshQSGRenderer(content);
            } else {
                entry->network = new SWMMLayerQSGRenderer(content);
            }
            m_compositionEntries.push_back(std::move(entry));
        }
        m_sceneDirty = true;
    }
    for (auto *layer : std::as_const(m_layers)) {
        if (auto *r = qobject_cast<SWMM2DResultsLayer *>(layer))
            r->setQsgOwnsRendering(nativeLayers.contains(r));
        if (auto *m = qobject_cast<SWMM2DMeshLayer *>(layer))
            m->setQsgOwnsRendering(nativeLayers.contains(m));
        if (auto *n = qobject_cast<SWMMModelLayer *>(layer); n && nativeLayers.contains(n)) {
            n->setQsgRenderKinds(
                SWMMModelLayer::QsgKinds(SWMMModelLayer::QsgNodes | SWMMModelLayer::QsgLinks |
                                         SWMMModelLayer::QsgCatch | SWMMModelLayer::QsgGages));
            m_qsg1DForced = true;
        }
    }
    m_compositionWidget->setGeometry(rect());
    m_compositionWidget->setClearColor(m_bgColor);
    for (const auto &entry : m_compositionEntries) {
        const int index = m_layers.indexOf(entry->layer);
        entry->group->setSize(size());
        entry->group->setZ(index);
        entry->group->setOpacity(entry->layer->opacity());
        entry->scene->setZ(index + .5);
        if (entry->results) {
            auto *layer = qobject_cast<SWMM2DResultsLayer *>(entry->layer.data());
            const bool cache = layer->highlightedCells().isEmpty() && layer->staticWaterCacheable();
            // Preserve arbitrary sublayer order and highlight priority. The
            // uncached renderer retains those arrangements without reordering.
            entry->group->setProperty("cacheStaticContent", cache);
            entry->results->setSeparateFlow(cache);
            entry->results->setSize(size());
            entry->results->setLayer(layer);
            entry->results->setMapExtent(m_extent);
            entry->particles->setLayer(cache ? layer : nullptr, cache ? entry->results : nullptr);
            entry->particles->setView(m_extent, size());
            // The other vector rows' streaks: one item each, above the layer's water.
            const auto rows = layer->animatedStreakRows();
            while (entry->rowParticles.size() > rows.size()) {
                entry->rowParticles.last()->setLayer(nullptr);
                delete entry->rowParticles.takeLast();
            }
            while (entry->rowParticles.size() < rows.size()) {
                auto *item = new MapFlowParticleItem(entry->particleParent);
                item->setZ(1);
                entry->rowParticles.append(item);
            }
            for (qsizetype i = 0; i < rows.size(); ++i) {
                entry->rowParticles[i]->setLayer(layer, entry->results, rows[i]);
                entry->rowParticles[i]->setView(m_extent, size());
            }
        }
        if (entry->mesh) {
            entry->mesh->setSize(size());
            entry->mesh->setLayer(qobject_cast<SWMM2DMeshLayer *>(entry->layer.data()));
            entry->mesh->setMapExtent(m_extent);
        }
        if (entry->network) {
            entry->network->setSize(size());
            entry->network->setLayer(qobject_cast<SWMMModelLayer *>(entry->layer.data()));
            entry->network->setMapExtent(m_extent);
        }
    }

    const qreal dpr = devicePixelRatioF();
    const QSize pixels(qRound(width() * dpr), qRound(height() * dpr));
    const bool gesture = m_isPanning || m_isZooming;
    const bool newView = m_sceneBufferExtent != m_extent || m_compositionCachePixels != pixels ||
                         !qFuzzyCompare(m_compositionCacheDpr, dpr);
    const bool rebuildCaches =
        layoutChanged ||
        ((!gesture || !m_compositionCachePixels.isValid()) && (m_sceneDirty || newView));
    if (rebuildCaches) {
        const QRectF source(m_extent.xMin(), -m_extent.yMax(), m_extent.width(), m_extent.height());
        QList<qreal> cpuBands;
        for (auto *item : m_scene->items(source, Qt::IntersectsItemBoundingRect)) {
            auto *top = item->topLevelItem();
            auto *owner = reinterpret_cast<OpenSWMMVisLayer *>(top->data(0).value<quintptr>());
            if (m_layers.contains(owner)) {
                if (auto *r = qobject_cast<SWMM2DResultsLayer *>(owner); r && r->qsgOwnsRendering())
                    continue;
                if (auto *m = qobject_cast<SWMM2DMeshLayer *>(owner); m && m->qsgOwnsRendering())
                    continue;
            }
            cpuBands.append(top->zValue());
        }
        const auto slice = [&](qreal minimum, qreal maximum) {
            // A transparent full-viewport texture still consumes CPU and GPU
            // memory. Native-only stack bands need no cached image at all.
            if (std::none_of(cpuBands.begin(), cpuBands.end(),
                             [&](qreal z) { return z >= minimum && z < maximum; }))
                return QImage();
            QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
            image.setDevicePixelRatio(dpr);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing |
                                   QPainter::SmoothPixmapTransform);
            m_scene->renderSlice(&painter, QRectF(rect()), source, minimum, maximum);
            return image;
        };
        m_sceneBuffer = slice(-std::numeric_limits<qreal>::infinity(),
                              m_layers.indexOf(nativeLayers.first()) * 1000.0);
        for (size_t i = 0; i < m_compositionEntries.size(); ++i) {
            const auto &entry = m_compositionEntries[i];
            const qreal minimum = m_layers.indexOf(entry->layer) * 1000.0;
            const qreal maximum =
                i + 1 < m_compositionEntries.size()
                    ? m_layers.indexOf(m_compositionEntries[i + 1]->layer) * 1000.0
                    : std::numeric_limits<qreal>::infinity();
            entry->scene->setImage(slice(minimum, maximum), QRectF(rect()));
        }
        m_sceneBufferExtent = m_extent;
        m_sceneDirty = false;
        m_compositionCachePixels = pixels;
        m_compositionCacheDpr = dpr;
    }
    const auto target = [this](const MapExtent &source) {
        if (!source.isValid())
            return QRectF(rect());
        const double sx = width() / m_extent.width(), sy = height() / m_extent.height();
        return QRectF((source.xMin() - m_extent.xMin()) * sx,
                      (m_extent.yMax() - source.yMax()) * sy, source.width() * sx,
                      source.height() * sy);
    };
    m_rasterTexture->setImage(m_mapBuffer, target(m_mapBufferExtent));
    m_sceneTexture->setImage(m_sceneBuffer, target(m_sceneBufferExtent));
    for (const auto &entry : m_compositionEntries) {
        entry->scene->setPosition(target(m_sceneBufferExtent).topLeft());
        entry->scene->setSize(target(m_sceneBufferExtent).size());
        const auto clip = OpenSWMM::Render::resolveMaskClip(entry->layer, entry->layer->maskSpec());
        entry->group->setProperty("maskEnabled", clip.ok);
        // Masks are viewport textures, retained between changes. Neither the
        // output nor its mask is read back during animation.
        if (clip.ok && (rebuildCaches || newView || entry->mask->size() != QSizeF(size()))) {
            QImage mask(pixels, QImage::Format_ARGB32_Premultiplied);
            mask.setDevicePixelRatio(dpr);
            const bool outside = clip.mode == OpenSWMM::Render::MaskMode::ClipOutside;
            mask.fill(outside ? Qt::white : Qt::transparent);
            QPainter painter(&mask);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setTransform(QTransform(width() / m_extent.width(), 0, 0,
                                            height() / m_extent.height(),
                                            -m_extent.xMin() * width() / m_extent.width(),
                                            m_extent.yMax() * height() / m_extent.height()));
            painter.setCompositionMode(QPainter::CompositionMode_Source);
            painter.fillPath(clip.path, outside ? Qt::transparent : Qt::white);
            painter.end();
            entry->mask->setImage(mask, QRectF(rect()));
        }
    }
    QPicture commands;
    QPainter recorder(&commands);
    recorder.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing |
                            QPainter::SmoothPixmapTransform);
    paintForeground(recorder);
    recorder.end();
    QImage foreground;
    QRect foregroundRect;
    if (!commands.boundingRect().isEmpty()) {
        foregroundRect = commands.boundingRect().adjusted(-2, -2, 2, 2).intersected(rect());
        if (!foregroundRect.isEmpty()) {
            foreground = QImage(
                QSize(qRound(foregroundRect.width() * dpr), qRound(foregroundRect.height() * dpr)),
                QImage::Format_ARGB32_Premultiplied);
            foreground.setDevicePixelRatio(dpr);
            foreground.fill(Qt::transparent);
            QPainter painter(&foreground);
            painter.translate(-foregroundRect.topLeft());
            painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing |
                                   QPainter::SmoothPixmapTransform);
            // QPicture records text against its own paint device. Replaying
            // those glyphs on a Retina image changes their rasterization;
            // use the picture only for bounds and paint at the actual DPR.
            paintForeground(painter);
        }
    }
    m_foregroundTexture->setZ(m_layers.size() + 1);
    m_foregroundTexture->setImage(foreground, foregroundRect);
    m_compositionWidget->show();
    // Bottom of the canvas's children: still over the canvas's own painting, but under the
    // floating widgets placed on the map (the legend), which raise() covered every frame.
    m_compositionWidget->lower();
    return true;
}

void MapCanvas::paintEvent(QPaintEvent * /*event*/)
{
    if (renderVisibleComposition()) {
        updateFlowAnimationTimer();
        return;
    }
    initializeLegacyRendering();

    // Opt-in profiling (openswmm.render.perf).
    const bool perfOn = lcRenderPerf().isDebugEnabled();
    QElapsedTimer paintTimer;
    if (perfOn)
        paintTimer.start();

    // Composite all layers into m_frameBuffer first, then blit in one call.
    // This eliminates any intermediate visual state that causes flickering.
    //
    // Allocate the backing image at device pixels and tag it with the
    // device-pixel ratio. QPainter then accepts logical coordinates from
    // every layer's render() exactly as before but rasterizes into the
    // full device-pixel resolution — without this, float tile rects on
    // Retina (DPR=2) display as sub-pixel seams.
    const qreal dpr = devicePixelRatioF();
    const QSize devSize(qRound(width() * dpr), qRound(height() * dpr));
    if (m_frameBuffer.size() != devSize || !qFuzzyCompare(m_frameBuffer.devicePixelRatio(), dpr)) {
        m_frameBuffer = QImage(devSize, QImage::Format_ARGB32_Premultiplied);
        m_frameBuffer.setDevicePixelRatio(dpr);
    }

    QPainter p(&m_frameBuffer);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing |
                     QPainter::SmoothPixmapTransform);

    // ---- Background -------------------------------------------------------
    // QPainter on m_frameBuffer operates in logical pixels (the image has
    // setDevicePixelRatio(dpr)) — fill the widget's logical rect, not the
    // image's device-pixel rect, otherwise the fill overshoots on Retina.
    p.fillRect(rect(), m_bgColor);

    // ---- Layer 1: raster layers -------------------------------------------
    // Always blit the pre-rendered raster buffer using the QGIS-style
    // stale-buffer transform. During pan/zoom this draws m_mapBuffer at a
    // translated/scaled destination rect — one drawImage call, fast enough
    // for smooth gesture feedback. The per-pixel reverse-projection inside
    // XYZTileLayer::render() is too expensive to run per mouse-move at
    // device-pixel resolution (8M+ samples on Retina), and Qt coalesces the
    // resulting slow paint events into a single mouse-up paint — which is
    // why pan appeared frozen until release.
    if (!m_mapBuffer.isNull()) {
        // QGIS-style stale-buffer transform.
        //
        // m_mapBuffer was rendered at m_mapBufferExtent. The current view is
        // at m_extent. If the user has panned or zoomed since the last render
        // completed, drawing the buffer at (0,0) puts the basemap at the wrong
        // place — the visible "flash" on mouse-up. Instead, compute the pixel
        // rect that maps the buffer's source-extent into the *current* view's
        // pixel space, then drawImage(rect, buffer). The stale tiles scroll
        // and scale smoothly until the new buffer arrives and slots in
        // exactly.
        if (m_mapBufferExtent.isValid() && m_extent.isValid() && m_extent.width() > 0 &&
            m_extent.height() > 0) {
            const double pxPerCanvasX = static_cast<double>(width()) / m_extent.width();
            const double pxPerCanvasY = static_cast<double>(height()) / m_extent.height();

            const double dstLeft = (m_mapBufferExtent.xMin() - m_extent.xMin()) * pxPerCanvasX;
            const double dstRight = (m_mapBufferExtent.xMax() - m_extent.xMin()) * pxPerCanvasX;
            const double dstTop = (m_extent.yMax() - m_mapBufferExtent.yMax()) * pxPerCanvasY;
            const double dstBottom = (m_extent.yMax() - m_mapBufferExtent.yMin()) * pxPerCanvasY;

            const QRectF dstRect(dstLeft, dstTop, dstRight - dstLeft, dstBottom - dstTop);
            if (dstRect.isValid() && !dstRect.isEmpty())
                p.drawImage(dstRect, m_mapBuffer);
            else
                p.drawImage(0, 0, m_mapBuffer);
        } else {
            p.drawImage(0, 0, m_mapBuffer);
        }
    }

    // The QSG framebuffer is a single overlay, so it cannot place a CPU
    // result view above its model. Resolve that ownership BEFORE painting
    // the scene, including the first frame after a reorder/visibility edit.
    bool modelBelow = false, resultsAboveModel = false;
    for (OpenSWMMVisLayer *layer : std::as_const(m_layers)) {
        if (!layer->isVisible() || layer->opacity() <= 0.)
            continue;
        if (qobject_cast<SWMMModelLayer *>(layer))
            modelBelow = true;
        if (modelBelow && qobject_cast<SWMMResultsLayer *>(layer))
            resultsAboveModel = true;
    }
    const bool orderedScene = resultsAboveModel || m_compositionOrderedFallback;
    if (orderedScene != m_resultsRequireOrderedScene) {
        m_resultsRequireOrderedScene = orderedScene;
        m_qsg1DForced = false;
        syncQsgRenderKindsFromPreferences();
        m_sceneDirty = true;
    }
    if (m_resultsRequireOrderedScene) {
        // Keep terrain and 2D results in that same ordered scene; leaving
        // either in the final GPU overlay would still cover the 1D output.
        for (OpenSWMMVisLayer *layer : std::as_const(m_layers)) {
            if (auto *model = qobject_cast<SWMMModelLayer *>(layer))
                model->setQsgRenderKinds(SWMMModelLayer::QsgNone);
            else if (auto *results = qobject_cast<SWMM2DResultsLayer *>(layer))
                results->setQsgOwnsRendering(false);
            else if (auto *mesh = qobject_cast<SWMM2DMeshLayer *>(layer))
                mesh->setQsgOwnsRendering(false);
        }
    }

    // Select legacy native owners before the CPU scene is rendered. In
    // particular, the first masked capture must already include its fill.
    const bool legacyNative = !m_resultsRequireOrderedScene &&
                              (m_qsgRenderer || m_qsg2DRenderer || m_qsgMeshRenderer) &&
                              m_qsgWidget;
    SWMMModelLayer *firstSwmm = nullptr;
    SWMM2DResultsLayer *want2D = nullptr;
    SWMM2DMeshLayer *wantMesh = nullptr;
    if (legacyNative) {
        for (OpenSWMMVisLayer *layer : std::as_const(m_layers)) {
            if (!layer->isVisible())
                continue;
            if (auto *sl = qobject_cast<SWMMModelLayer *>(layer)) {
                firstSwmm = sl;
                break;
            }
        }

        // VS.8 — a single SWMM2DResultsQSGRenderer can own one 2D results
        // layer. Choose the topmost visible 2D layer so the QSG framebuffer
        // composes in the same stack order as the QGraphicsScene. If that
        // top layer needs CPU-only masking, keep every 2D results layer on the
        // CPU path; drawing a lower QSG layer above a masked top layer would
        // invert their visual order.
        SWMM2DResultsLayer *top2D = nullptr;
        for (int i = int(m_layers.size()) - 1; i >= 0; --i) {
            OpenSWMMVisLayer *layer = m_layers.at(i);
            if (!layer || !layer->isVisible())
                continue;
            if (auto *rl = qobject_cast<SWMM2DResultsLayer *>(layer)) {
                top2D = rl;
                break;
            }
        }
        want2D = (top2D && m_qsg2DRenderer && !top2D->maskSpec().enabled) ? top2D : nullptr;
        const bool own2D = want2D != nullptr;

        // Mesh Tiled LOD P1.1 — same single-owner rule for the terrain mesh:
        // topmost visible SWMM2DMeshLayer, gated by the Rendering/
        // QsgMeshEnabled preference and the OPENSWMM_QSG_MESH=0 env
        // kill-switch. A masked mesh layer stays on the CPU path (the QSG
        // renderer has no mask support). And when a visible 2D results layer
        // must render on the CPU (want2D == nullptr while top2D exists), the
        // mesh stays CPU too — a QSG mesh would composite ABOVE the
        // CPU-painted flood map and invert their visual order.
        static const bool kQsgMeshEnvOff =
            qEnvironmentVariable("OPENSWMM_QSG_MESH") == QLatin1String("0");
        SWMM2DMeshLayer *topMesh = nullptr;
        for (int i = int(m_layers.size()) - 1; i >= 0; --i) {
            OpenSWMMVisLayer *layer = m_layers.at(i);
            if (!layer || !layer->isVisible())
                continue;
            if (auto *ml = qobject_cast<SWMM2DMeshLayer *>(layer)) {
                topMesh = ml;
                break;
            }
        }
        wantMesh = (topMesh && m_qsgMeshRenderer && !kQsgMeshEnvOff &&
                    PreferencesManager::instance()->qsgMeshRenderEnabled() &&
                    !topMesh->maskSpec().enabled && (own2D || !top2D))
                       ? topMesh
                       : nullptr;
        const bool ownMesh = wantMesh != nullptr;

        // Ownership handoff — the setters no-op when unchanged, and their
        // repaintRequested emissions only schedule (not re-enter) a paint.
        for (OpenSWMMVisLayer *layer : std::as_const(m_layers)) {
            if (auto *rl = qobject_cast<SWMM2DResultsLayer *>(layer))
                rl->setQsgOwnsRendering(rl == want2D);
            else if (auto *ml = qobject_cast<SWMM2DMeshLayer *>(layer))
                ml->setQsgOwnsRendering(ml == wantMesh);
        }
        if (m_qsgCached2DLayer && m_qsgCached2DLayer != want2D)
            m_qsgCached2DLayer->setQsgOwnsRendering(false);
        if (m_qsgCachedMeshLayer && m_qsgCachedMeshLayer != wantMesh)
            m_qsgCachedMeshLayer->setQsgOwnsRendering(false);

        // While the flood map (or, since Mesh Tiled LOD P1.1, the terrain
        // mesh) renders in the QSG frame, the 1D network must render there
        // too (above it) — a CPU-painted network in the scene buffer would
        // composite UNDER them. Force the kinds on and restore the
        // preference-derived mask when the QSG-owned 2D layers go away.
        if ((own2D || ownMesh) && firstSwmm &&
            firstSwmm->qsgRenderKinds() == SWMMModelLayer::QsgNone) {
            firstSwmm->setQsgRenderKinds(
                SWMMModelLayer::QsgKinds(SWMMModelLayer::QsgNodes | SWMMModelLayer::QsgLinks |
                                         SWMMModelLayer::QsgCatch | SWMMModelLayer::QsgGages));
            m_qsg1DForced = true;
        } else if (!own2D && !ownMesh && m_qsg1DForced) {
            m_qsg1DForced = false;
            syncQsgRenderKindsFromPreferences();
        }
    }
    const bool own2D = want2D != nullptr;
    const bool ownMesh = wantMesh != nullptr;

    // ---- Layer 2: vector scene items ----------------------------------------
    // The vector scene (2D mesh, GIS vectors, annotations) is expensive to
    // render on a large mesh, so the cost is scoped to *active pan/zoom
    // gestures* only: during a gesture we blit the cached m_sceneBuffer with
    // the basemap's stale-buffer transform, so the gesture stays smooth
    // regardless of triangle count. When NOT in a gesture we render the scene
    // live — so selection, the mesh profile tool, hover, and any scene edit
    // are immediately visible (the spatial-grid cull and the LOD overview keep
    // this affordable) — and keep m_sceneBuffer current for the next gesture.
    if (m_extent.isValid() && width() > 0 && height() > 0 && m_scene) {
        const bool gesture = m_isPanning || m_isZooming;
        if (gesture && !m_sceneBuffer.isNull() && m_sceneBufferExtent.isValid() &&
            m_extent.width() > 0 && m_extent.height() > 0) {
            // Fast path: stale-buffer transform (same math as the basemap).
            const double pxPerCanvasX = double(width()) / m_extent.width();
            const double pxPerCanvasY = double(height()) / m_extent.height();
            const double dstLeft = (m_sceneBufferExtent.xMin() - m_extent.xMin()) * pxPerCanvasX;
            const double dstRight = (m_sceneBufferExtent.xMax() - m_extent.xMin()) * pxPerCanvasX;
            const double dstTop = (m_extent.yMax() - m_sceneBufferExtent.yMax()) * pxPerCanvasY;
            const double dstBottom = (m_extent.yMax() - m_sceneBufferExtent.yMin()) * pxPerCanvasY;
            const QRectF dstRect(dstLeft, dstTop, dstRight - dstLeft, dstBottom - dstTop);
            if (dstRect.isValid() && !dstRect.isEmpty())
                p.drawImage(dstRect, m_sceneBuffer);
            else
                p.drawImage(0, 0, m_sceneBuffer);
        } else {
            // P2 — reuse the cached scene buffer when nothing scene-affecting
            // changed since it was rendered at this exact extent/size. Tile
            // arrivals and decoration-only repaints then skip the full
            // QGraphicsScene rasterization (the dominant GUI-thread cost on
            // large models). Any doubt → re-render.
            const QSize wantDev(qRound(width() * dpr), qRound(height() * dpr));
            const bool sceneCacheValid =
                !m_sceneDirty && !m_sceneBuffer.isNull() && m_sceneBufferExtent.isValid() &&
                m_sceneBufferExtent == m_extent && m_sceneBuffer.size() == wantDev &&
                qFuzzyCompare(m_sceneBuffer.devicePixelRatio(), dpr);
            if (!sceneCacheValid) {
                QElapsedTimer sceneTimer;
                if (perfOn)
                    sceneTimer.start();
                // `develop` (also refreshes the cache for the next gesture).
                renderSceneBuffer();
                if (perfOn)
                    qCDebug(lcRenderPerf).noquote()
                        << QStringLiteral("[paint.sceneRender] %1 ms").arg(sceneTimer.elapsed());
            }
            if (!m_sceneBuffer.isNull())
                p.drawImage(0, 0, m_sceneBuffer);
        }
    }

    // ---- Layer 2b: SWMM layer QSG rendering (Phase B.RHI) -----------------
    // The QQuickWidget runs off-screen (WA_DontShowOnScreen), so its FBO
    // content is never composited by the OS window server on top of the
    // MapCanvas — which was the cause of two bugs:
    //   • Basemap/DTM/mesh invisible — the opaque Metal layer blocked them.
    //   • Selection highlight missing — async update() meant updatePaintNode()
    //     was not called before the frame was presented.
    //
    // We now drive the rendering ourselves inside paintEvent():
    //   1. Push current canvas state (layer + extent) to the renderer.
    //   2. repaint() — synchronous: QQuickWidget::paintEvent() fires,
    //      QSG sync() calls updatePaintNode() for all dirty items (the
    //      selection-flag arrays are current by this point), then render()
    //      rasterizes into the internal FBO.
    //   3. grabFramebuffer() reads the FBO → QImage.
    //   4. drawImage() into m_frameBuffer AFTER basemap / DTM / mesh so
    //      the stacking order is deterministic and all layers are visible.
    if (legacyNative) {
        // §QSG-1: skip the GPU render + readback entirely when no kind
        // is owned by the QSG overlay (the default Preferences state).
        // grabFramebuffer() is the single most expensive thing in
        // paintEvent on large models — running it on every paint when
        // it's drawing nothing was the silent killer of pan/zoom
        // responsiveness even with the QSG path nominally "off".
        const bool qsgActive =
            (firstSwmm && firstSwmm->qsgRenderKinds() != SWMMModelLayer::QsgNone) || own2D ||
            ownMesh;
        if (!qsgActive) {
            // Skip the QSG render entirely; CPU layeritem owns every kind.
        } else {
            // QGIS-style stale-buffer transform for the QSG framebuffer.
            // The cache is regrabbed only when the SWMM overlay's content
            // actually changed (selection, symbology, layer swap, widget
            // resize) — extent drift during pan/zoom does NOT trigger a
            // regrab. During a gesture the cached frame is blitted into a
            // translated/scaled destination rect that maps the extent it
            // was rendered at (m_qsgCachedExtent) into the current
            // viewport. End-of-gesture refresh marks m_qsgFrameDirty
            // (see refreshLayerItems) so the next paint regrabs.
            // grabFramebuffer() is the most expensive single call in
            // paintEvent on large models; this path mirrors the basemap
            // m_mapBuffer treatment a few lines above.
            const bool layerChanged = (firstSwmm != m_qsgCachedLayer) ||
                                      (want2D != m_qsgCached2DLayer) ||
                                      (wantMesh != m_qsgCachedMeshLayer);
            const bool sizeChanged =
                (size() != m_qsgCachedSize) ||
                !qFuzzyCompare(m_qsgFrameCache.devicePixelRatio(), devicePixelRatioF());
            // Content-revision guard. m_qsgFrameDirty is cleared by the grab
            // below, so a renderer that learns of a change *after* the canvas
            // consumed the flag would otherwise never be regrabbed — its
            // freshly rebuilt scene graph would sit in the offscreen widget
            // while the canvas kept compositing the stale cached image. The
            // renderers bump contentRevision() at the moment they are marked
            // dirty, which makes the cache content-keyed as well as
            // extent/layer/size-keyed.
            const bool contentChanged = (qsgContentRevision() != m_qsgCachedContentRev);
            // Scrub-diagnosis probe — pairs with the [2D-qsg] sync logs to
            // show whether a slider tick reached the regrab at all.
            static const bool kQsgDebug = qEnvironmentVariableIsSet("OPENSWMM_2D_RENDER_DEBUG");
            if (kQsgDebug)
                qDebug("[2D-canvas] paint: regrab=%d (dirty=%d layerChg=%d "
                       "sizeChg=%d contentChg=%d cacheNull=%d) own2D=%d 2Dt=%d",
                       int(m_qsgFrameDirty || layerChanged || sizeChanged || contentChanged ||
                           m_qsgFrameCache.isNull()),
                       int(m_qsgFrameDirty), int(layerChanged), int(sizeChanged),
                       int(contentChanged), int(m_qsgFrameCache.isNull()), int(own2D),
                       want2D ? want2D->currentTimeIndex() : -999);
            if (m_qsgFrameDirty || layerChanged || sizeChanged || contentChanged ||
                m_qsgFrameCache.isNull()) {
                const qreal qsgDpr = devicePixelRatioF();
                const qreal backingDpr = m_qsgWidget->quickWindow()->effectiveDevicePixelRatio();
                const qreal overlayScale = qsgDpr / (backingDpr > 0 ? backingDpr : qreal(1));
                if (m_qsgRenderer) {
                    m_qsgRenderer->setOpacity(firstSwmm ? firstSwmm->opacity() : 1.0);
                    m_qsgRenderer->setLayer(firstSwmm);
                    m_qsgRenderer->setMapExtent(m_extent);
                }
                if (m_qsg2DRenderer) {
                    m_qsg2DRenderer->setOpacity(want2D ? want2D->opacity() : 1.0);
                    m_qsg2DRenderer->setProperty("canvasDevicePixelRatio", overlayScale);
                    m_qsg2DRenderer->setLayer(want2D);
                    m_qsg2DRenderer->setMapExtent(m_extent);
                }
                if (m_qsgMeshRenderer) {
                    m_qsgMeshRenderer->setOpacity(wantMesh ? wantMesh->opacity() : 1.0);
                    m_qsgMeshRenderer->setLayer(wantMesh);
                    m_qsgMeshRenderer->setMapExtent(m_extent);
                }

                // Match device pixels exactly once. Some hidden QQuickWidget
                // windows report DPR=1; others inherit the screen/Qt scale.
                // Always multiplying by the canvas DPR makes those latter
                // windows allocate DPR-squared textures on HiDPI screens.
                const QSize wantedOverlay(qRound(width() * overlayScale),
                                          qRound(height() * overlayScale));
                if (m_qsgWidget->size() != wantedOverlay)
                    m_qsgWidget->resize(wantedOverlay);

                // Synchronous render: updatePaintNode() executes here so the
                // selection overlay reflects the latest flag arrays.
                // QSG-2D-1M Phase 1 — with OPENSWMM_RENDER_PERF=1, time the
                // two expensive halves of the QSG round trip (sync/render vs
                // GPU readback) so per-frame cost can be attributed.
                const bool kPerfOn = OpenSWMM::Render::Qsg2DRenderStats::loggingEnabled();
                QElapsedTimer perfTimer;
                if (kPerfOn)
                    perfTimer.start();
                m_qsgWidget->repaint();
                const double repaintMs = kPerfOn ? perfTimer.nsecsElapsed() / 1e6 : -1.0;
                if (kPerfOn)
                    perfTimer.restart();
                m_qsgFrameCache = m_qsgWidget->grabFramebuffer();
                ++m_compositionStats.fallbackReadbacks;
                if (kPerfOn) {
                    OpenSWMM::Render::Qsg2DRenderStats canvasStats;
                    canvasStats.rendererName = QStringLiteral("canvas");
                    canvasStats.repaintMs = repaintMs;
                    canvasStats.grabMs = perfTimer.nsecsElapsed() / 1e6;
                    canvasStats.logIfEnabled();
                }
                m_qsgFrameCache.setDevicePixelRatio(qsgDpr);
                m_qsgFrameDirty = false;
                // Read AFTER the setters and the synchronous repaint above:
                // setLayer() bumps the revision, so sampling it earlier would
                // leave a permanent mismatch and regrab on every paint.
                m_qsgCachedContentRev = qsgContentRevision();
                m_qsgCachedLayer = firstSwmm;
                m_qsgCached2DLayer = want2D;
                m_qsgCachedMeshLayer = wantMesh;
                m_qsgCachedExtent = m_extent;
                m_qsgCachedSize = size();
            }

            // Composite the cached QSG frame into m_frameBuffer on top of
            // the basemap / DTM / mesh layers. When the current viewport
            // has drifted from the cached extent (mid-pan, mid-zoom)
            // compute the same dst-rect transform the basemap blit uses
            // and draw scaled — one drawImage call, no GPU readback.
            // Trade-off matches QGIS basemap behavior: a thin
            // background-colored strip appears at the leading edge of
            // the drag until refresh() triggers a fresh grab.
            if (!m_qsgFrameCache.isNull()) {
                if (m_qsgCachedExtent.isValid() && m_extent.isValid() && m_extent.width() > 0 &&
                    m_extent.height() > 0) {
                    const double pxPerCanvasX = static_cast<double>(width()) / m_extent.width();
                    const double pxPerCanvasY = static_cast<double>(height()) / m_extent.height();

                    const double dstLeft =
                        (m_qsgCachedExtent.xMin() - m_extent.xMin()) * pxPerCanvasX;
                    const double dstRight =
                        (m_qsgCachedExtent.xMax() - m_extent.xMin()) * pxPerCanvasX;
                    const double dstTop =
                        (m_extent.yMax() - m_qsgCachedExtent.yMax()) * pxPerCanvasY;
                    const double dstBottom =
                        (m_extent.yMax() - m_qsgCachedExtent.yMin()) * pxPerCanvasY;

                    const QRectF dstRect(dstLeft, dstTop, dstRight - dstLeft, dstBottom - dstTop);
                    if (dstRect.isValid() && !dstRect.isEmpty())
                        p.drawImage(dstRect, m_qsgFrameCache);
                    else
                        p.drawImage(0, 0, m_qsgFrameCache);
                } else {
                    p.drawImage(0, 0, m_qsgFrameCache);
                }
            }
        } // close `} else {` for qsgActive path
    }

    paintForeground(p);
    updateFlowAnimationTimer();

    p.end(); // finalize m_frameBuffer before blitting

    if (perfOn)
        qCDebug(lcRenderPerf).noquote() << QStringLiteral("[paint.total] %1 ms gesture=%2")
                                               .arg(paintTimer.elapsed())
                                               .arg((m_isPanning || m_isZooming) ? 1 : 0);

    // ---- Blit the completed frame to the screen in one atomic operation ----
    QPainter screen(this);
    screen.drawImage(0, 0, m_frameBuffer);
}

void MapCanvas::paintForeground(QPainter &p)
{
    OpenSWMMVisAnnotationLayer::paintLayers(p, m_layers, m_extent, m_canvasSRS, size());

    // ---- Layer 2c: profile overlays (above the QSG flood-map mesh) --------
    // Drawn here — after the QSG frame is composited — so traced profile
    // lines, accepted 1D profile paths, alternative candidates, and markers
    // are never hidden by the 2D mesh. A QGraphicsScene item can't achieve
    // this: the whole scene buffer composites UNDER the QSG frame above.
    // Scene coords (sx = mapX, sy = -mapY) map to device pixels through the
    // same m_extent the basemap/scene/QSG all use, so overlays stay aligned
    // with the mesh at every zoom.
    if (m_meshProfileOverlay) {
        m_meshProfileOverlay->paint(p, [this](const QPointF &sp) {
            int px = 0, py = 0;
            toPixelCoords(sp.x(), -sp.y(), px, py);
            return QPointF(px, py);
        });
    }
    if (m_profilePathOverlay) {
        m_profilePathOverlay->paintOverlay(p, [this](const QPointF &sp) {
            int px = 0, py = 0;
            toPixelCoords(sp.x(), -sp.y(), px, py);
            return QPointF(px, py);
        });
    }
    // Panels' overlays (the Particle Tracking release geometry), bound with addOverlay().
    for (const MapOverlay *overlay : m_overlays) {
        overlay->paintOverlay(p, [this](const QPointF &sp) {
            int px = 0, py = 0;
            toPixelCoords(sp.x(), -sp.y(), px, py);
            return QPointF(px, py);
        });
    }

    // Selection locator — last of the map-space overlays so the beacon is
    // never buried under a profile path or the QSG mesh frame.
    if (m_selectionBeacon && !m_selectionBeacon->isEmpty()) {
        m_selectionBeacon->paint(
            p,
            [this](const QPointF &sp) {
                int px = 0, py = 0;
                toPixelCoords(sp.x(), -sp.y(), px, py);
                return QPointF(px, py);
            },
            size());
    }

    // ---- Layer 3: tool overlay (rubber-band, measure, etc.) ---------------
    if (m_activeTool)
        m_activeTool->paint(&p, m_extent, m_canvasSRS);

    // ---- Layer 4: decorations ---------------------------------------------
    if (m_showScaleBar)
        renderScaleBar(p);

    if (m_showCoords)
        renderCoordinates(p, m_lastMouseMapX, m_lastMouseMapY);

    if (m_terrainZ.has_value())
        renderTerrainLabel(p);
}

void MapCanvas::advanceFlowAnimation()
{
    if (!isVisible() || window()->isMinimized()) {
        m_flowTimer->stop();
        return;
    }
    const double elapsed = m_flowClock.nsecsElapsed() / 1e9;
    m_flowClock.restart();
    bool active = false;
    for (auto *layer : std::as_const(m_layers)) {
        auto *flow = qobject_cast<SWMM2DResultsLayer *>(layer);
        if (!flow || !flow->flowAnimationActive())
            continue;
        if (!flow->m_sceneBBox.intersects(
                QRectF(m_extent.xMin(), -m_extent.yMax(), m_extent.width(), m_extent.height())))
            continue;
        active = true;
        flow->advanceFlowStreaks(elapsed);
    }
    if (!active)
        m_flowTimer->stop();
}

void MapCanvas::updateFlowAnimationTimer()
{
    bool animateFlow = false;
    for (auto *layer : std::as_const(m_layers)) {
        auto *flow = qobject_cast<SWMM2DResultsLayer *>(layer);
        if (flow && flow->flowAnimationActive() &&
            flow->m_sceneBBox.intersects(
                QRectF(m_extent.xMin(), -m_extent.yMax(), m_extent.width(), m_extent.height())))
            animateFlow = true;
    }
    if (animateFlow && m_flowTimer->interval() != 16)
        m_flowTimer->setInterval(16);
    if (animateFlow && !m_flowTimer->isActive()) {
        m_flowClock.start();
        m_flowTimer->start();
    }
    if (!animateFlow)
        m_flowTimer->stop();
}

// ---------------------------------------------------------------------------
// View transform management (overlay kept in sync with raster buffer)
// ---------------------------------------------------------------------------

void MapCanvas::applyExtentToOverlay()
{
    if (!m_extent.isValid() || width() <= 0 || height() <= 0)
        return;

    // Scene convention: sx = map_x, sy = -map_y (Y-up in scene, Y-down on screen)
    const double s = static_cast<double>(width()) / m_extent.width();
    const double dx = -m_extent.xMin() * s;
    const double dy = m_extent.yMax() * s;

    QTransform t(s, 0.0, 0.0, s, dx, dy);
    m_overlayView->setTransform(t);

    ensureOverlaySceneRectCovers(overlayVisibleSceneRect());
}

QRectF MapCanvas::overlayVisibleSceneRect() const
{
    // Do NOT use m_overlayView->viewport()->rect() — that view is hidden, so
    // its viewport rect is stale on macOS.  Derive from the transform directly.
    const QTransform &t = m_overlayView->transform();
    const double s = t.m11();
    if (s < 1e-12)
        return {};
    return QRectF(-t.dx() / s, -t.dy() / s, (double)width() / s, (double)height() / s);
}

void MapCanvas::ensureOverlaySceneRectCovers(const QRectF &needed)
{
    const double s = qAbs(m_overlayView->transform().m11());
    if (qFuzzyIsNull(s))
        return;

    const double marginW = width() / s * 3.0;
    const double marginH = height() / s * 3.0;

    QRectF padded = needed.adjusted(-marginW, -marginH, marginW, marginH);
    QRectF sr = m_scene->sceneRect();
    if (!sr.contains(padded))
        m_scene->setSceneRect(sr.united(padded));
}

void MapCanvas::updateLayerZValues()
{
    for (int i = 0; i < m_layers.count(); ++i)
        m_layers[i]->setLayerZValue(i * 1000.0);
}

// ---------------------------------------------------------------------------
// Event routing
// ---------------------------------------------------------------------------

void MapCanvas::mousePressEvent(QMouseEvent *event)
{
    // Global middle-mouse pan: works regardless of which tool is active.
    if (event->button() == Qt::MiddleButton) {
        m_middlePanActive = true;
        m_middlePanStart = event->pos();
        beginPan();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    if (m_activeTool)
        m_activeTool->mousePressEvent(event);
}

void MapCanvas::mouseMoveEvent(QMouseEvent *event)
{
    m_lastMousePxX = event->pos().x();
    m_lastMousePxY = event->pos().y();
    toMapCoords(m_lastMousePxX, m_lastMousePxY, m_lastMouseMapX, m_lastMouseMapY);
    emit cursorPositionChanged(m_lastMouseMapX, m_lastMouseMapY);

    if (m_showCoords || m_terrainZ.has_value())
        update();

    if (m_middlePanActive) {
        QPoint delta = event->pos() - m_middlePanStart;
        m_middlePanStart = event->pos();
        translateViewBy(delta.x(), delta.y());
        event->accept();
        return;
    }

    if (m_activeTool)
        m_activeTool->mouseMoveEvent(event);
}

void MapCanvas::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::MiddleButton && m_middlePanActive) {
        m_middlePanActive = false;
        setCursor(m_activeTool ? m_activeTool->cursor() : Qt::ArrowCursor);
        endPan();
        event->accept();
        return;
    }
    if (m_activeTool)
        m_activeTool->mouseReleaseEvent(event);
}

void MapCanvas::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (m_activeTool)
        m_activeTool->mouseDoubleClickEvent(event);
}

void MapCanvas::wheelEvent(QWheelEvent *event)
{
    // Scroll-wheel zoom is always active, regardless of which tool is selected.
    double angle = event->angleDelta().y();
    if (!qFuzzyIsNull(angle)) {
        double factor = (angle > 0) ? 1.5 : (1.0 / 1.5);
        zoomAroundCursor(factor, event->position().toPoint());
        event->accept();
        return;
    }
    // Non-vertical scroll (e.g., horizontal trackpad): delegate to the tool.
    if (m_activeTool)
        m_activeTool->wheelEvent(event);
}

void MapCanvas::keyPressEvent(QKeyEvent *event)
{
    // A11y (UI redesign P9): keyboard map navigation. Arrows/+/- are
    // claimed by no map tool (they use Escape/Enter/Delete and letters),
    // so handling them first steals nothing from the active tool.
    const double step = (event->modifiers() & Qt::ShiftModifier) ? 0.02 : 0.10;
    const double panX = m_extent.width() * step;
    const double panY = m_extent.height() * step;
    switch (event->key()) {
    case Qt::Key_Left:
        pan(-panX, 0.0);
        event->accept();
        return;
    case Qt::Key_Right:
        pan(+panX, 0.0);
        event->accept();
        return;
    case Qt::Key_Up:
        pan(0.0, +panY);
        event->accept();
        return;
    case Qt::Key_Down:
        pan(0.0, -panY);
        event->accept();
        return;
    case Qt::Key_Plus:
    case Qt::Key_Equal:
        zoomIn();
        event->accept();
        return;
    case Qt::Key_Minus:
        zoomOut();
        event->accept();
        return;
    default:
        break;
    }
    if (m_activeTool)
        m_activeTool->keyPressEvent(event);
}

void MapCanvas::keyReleaseEvent(QKeyEvent *event)
{
    if (m_activeTool)
        m_activeTool->keyReleaseEvent(event);
}

// ---------------------------------------------------------------------------
// Hover tooltip (Slice R Phase 4)
//
// Qt fires a QEvent::ToolTip on the widget under the cursor after a short
// hover delay. We intercept it here, hit-test the position against every
// visible SWMMModelLayer's pickAt API, and hand Qt a formatted tooltip via
// QToolTip::showText. Returning true on a hit tells Qt we handled the
// event so it doesn't re-fire the default empty tooltip.
// ---------------------------------------------------------------------------

namespace
{

// Build a small multi-line tooltip from the layer's identifyByName
// attributes. Node / Rain-Gage rows get X/Y. Link rows show link type.
// Subcatchment rows show the polygon vertex count. Header is the
// element kind + name in bold HTML.
/**
 * @param[in] sl Optional borrowed model, null gives empty.
 * @param[in] name Exact object ID, empty gives empty.
 * @return HTML-escaped object name/type and available subtype/XY (2 decimals)/vertex-count rows
 *   from identifyByName, empty if no attributes. Coordinate values remain layer/model units; no
 *   projection. Palette placeholder-text color supplies secondary text. No selection or model
 *   mutation.
 */
QString buildTooltip(SWMMModelLayer *sl, const QString &name)
{
    if (!sl || name.isEmpty())
        return {};
    const QVariantMap a = sl->identifyByName(name);
    if (a.isEmpty())
        return {};

    const QString kind = a.value(QStringLiteral("Type")).toString();
    QString html;
    // Secondary text rides the palette hint color so tooltip HTML stays
    // legible on both themes (was a hardcoded #444).
    html +=
        QStringLiteral("<b>%1</b><br/><span style='color:%2'>%3</span>")
            .arg(name.toHtmlEscaped(),
                 QGuiApplication::palette().color(QPalette::PlaceholderText).name(QColor::HexRgb),
                 kind.toHtmlEscaped());

    auto addRow = [&](const QString &label, const QString &value) {
        if (value.isEmpty())
            return;
        html += QStringLiteral("<br/>%1: %2").arg(label.toHtmlEscaped(), value.toHtmlEscaped());
    };

    const QString nt = a.value(QStringLiteral("Node type")).toString();
    addRow(QObject::tr("Node type"), nt);
    const QString lt = a.value(QStringLiteral("Link type")).toString();
    addRow(QObject::tr("Link type"), lt);

    if (a.contains(QStringLiteral("X")) && a.contains(QStringLiteral("Y"))) {
        const double x = a.value(QStringLiteral("X")).toDouble();
        const double y = a.value(QStringLiteral("Y")).toDouble();
        addRow(QObject::tr("Coord"), QStringLiteral("%1, %2").arg(x, 0, 'f', 2).arg(y, 0, 'f', 2));
    }

    const int vc = a.value(QStringLiteral("Vertex count"), -1).toInt();
    if (vc >= 0)
        addRow(QObject::tr("Vertices"), QString::number(vc));
    const int pvc = a.value(QStringLiteral("Polygon vertices"), -1).toInt();
    if (pvc >= 0)
        addRow(QObject::tr("Polygon vertices"), QString::number(pvc));

    return html;
}

} // anonymous

bool MapCanvas::event(QEvent *event)
{
    if (event->type() == QEvent::Gesture) {
        gestureEvent(static_cast<QGestureEvent *>(event));
        return true;
    }
    if (event->type() == QEvent::ToolTip) {
        auto *help = static_cast<QHelpEvent *>(event);
        const QPoint pixel = help->pos();

        // Convert to map coords + tolerance — 12 canvas pixels is
        // roughly matches the Select tool's click tolerance and keeps
        // the tooltip trigger area forgiving without being promiscuous.
        double mx = 0.0, my = 0.0;
        toMapCoords(pixel.x(), pixel.y(), mx, my);
        double mx2 = 0.0, my2 = 0.0;
        toMapCoords(pixel.x() + 12, pixel.y() + 12, mx2, my2);
        const double tol = std::max(std::abs(mx2 - mx), std::abs(my2 - my));

        for (OpenSWMMVisLayer *l : std::as_const(m_layers)) {
            if (!l->isVisible())
                continue;
            auto *sl = qobject_cast<SWMMModelLayer *>(l);
            if (!sl)
                continue;

            const auto pr = sl->pickAt(mx, my, tol);
            if (!pr.valid)
                continue;
            const QString tip = buildTooltip(sl, pr.name);
            if (tip.isEmpty())
                continue;

            QToolTip::showText(help->globalPos(), tip, this);
            event->accept();
            return true;
        }
        // No hit — hide any lingering tooltip and pass through.
        QToolTip::hideText();
        event->ignore();
        return true;
    }
    return QWidget::event(event);
}

void MapCanvas::gestureEvent(QGestureEvent *event)
{
    auto *pinch = static_cast<QPinchGesture *>(event->gesture(Qt::PinchGesture));
    if (!pinch)
        return;

    if (pinch->changeFlags() & QPinchGesture::ScaleFactorChanged) {
        // QPinchGesture::scaleFactor() is the *incremental* factor since
        // the previous gestureUpdated, which composes cleanly with our
        // existing zoom step. centerPoint() is in global screen
        // coordinates — must convert to viewport pixels.
        const QPoint vp = mapFromGlobal(pinch->centerPoint().toPoint());
        zoomAroundCursor(pinch->scaleFactor(), vp);
    }
    event->accept();
}

void MapCanvas::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    // No QSG widget visibility management needed — WA_DontShowOnScreen means
    // it is never presented by the OS, so there is no MDI-tab bleeding risk.
    // The canvas's own repaint cycle drives the QSG render via repaint() +
    // grabFramebuffer() in paintEvent().
    //
    // DPR sync: the offscreen QSG widget defaults to the primary screen
    // (DPR may differ from MapCanvas's screen). Match it to MapCanvas
    // so grabFramebuffer() returns pixels at the same device resolution
    // as the basemap/raster layers — otherwise on multi-monitor or
    // mismatched-Retina setups the overlay composites half-density.
    if (m_qsgWidget) {
        if (QWindow *qw = m_qsgWidget->windowHandle()) {
            if (QScreen *target = window() && window()->windowHandle()
                                      ? window()->windowHandle()->screen()
                                      : screen())
                qw->setScreen(target);
        }
    }
    refresh();
}

void MapCanvas::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
}

void MapCanvas::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);

    // Keep the hidden QGraphicsView overlay sized to the canvas.
    m_overlayView->setGeometry(rect());
    // Keep the off-screen QSG widget sized to the canvas so grabFramebuffer()
    // returns an image that matches m_frameBuffer exactly.
    if (m_qsgWidget)
        m_qsgWidget->resize(rect().size());

    if (m_requestedExtent.isValid())
        m_extent = arCorrectedExtent(m_requestedExtent);
    else if (m_extent.isValid())
        m_extent = arCorrectedExtent(m_extent);
    applyExtentToOverlay();
    emit scaleChanged(scale());

    // Re-render at the new size so raster tiles match the widget dimensions.
    // This is essential when the canvas first becomes visible (e.g. switching
    // from the Welcome tab) or when the window is resized.
    if (width() > 0 && height() > 0)
        refresh();
}

// ---------------------------------------------------------------------------
// Private slots
// ---------------------------------------------------------------------------

void MapCanvas::onLayerRepaintRequested()
{
    if (auto *flow = qobject_cast<SWMM2DResultsLayer *>(sender());
        flow && flow->flowOnlyRepaint() && m_compositionActive && flow->qsgOwnsRendering()) {
        updateFlowAnimationTimer();
        update();
        return;
    }
    // Only invalidate the cached QSG framebuffer when a layer the QSG
    // overlay renders signaled — basemap-tile-arrived and other
    // non-SWMM repaints don't change the QSG overlay, and re-grabbing
    // for those was the dominant cost of paintEvent on large models.
    // VS.8 — 2D results layers live in the overlay too (animation ticks
    // and style edits arrive through this same channel).
    if (qobject_cast<SWMMModelLayer *>(sender()) || qobject_cast<SWMM2DResultsLayer *>(sender()) ||
        qobject_cast<SWMM2DMeshLayer *>(sender())) // Mesh Tiled LOD P1.1
        m_qsgFrameDirty = true;
    // P2 — non-raster layers paint through the QGraphicsScene, so their
    // repaint requests invalidate the cached scene buffer. Raster senders
    // (basemap/DEM tile arrivals) leave it valid — that skip is the win.
    auto *senderLayer = qobject_cast<OpenSWMMVisLayer *>(sender());
    if (!senderLayer || !senderLayer->isRasterLayer())
        m_sceneDirty = true;
    // Schedule a canvas repaint; paintEvent() will drive the QSG render
    // synchronously via repaint() + grabFramebuffer() when needed so the
    // selection highlight is always current when the frame is composed.
    refresh();
}

// ---------------------------------------------------------------------------
// Pan state
// ---------------------------------------------------------------------------

void MapCanvas::beginPan()
{
    m_isPanning = true;
    m_panStartExtent = m_extent;

    // P3 — fill blank margins DURING the drag: a repeating tick warms the
    // raster tile caches at the live drag extent and starts a render job
    // (cancel-and-replace, worker thread). Lazily created like m_rasterTimer.
    if (!m_dragRenderTimer) {
        m_dragRenderTimer = new QTimer(this);
        m_dragRenderTimer->setInterval(200);
        connect(m_dragRenderTimer, &QTimer::timeout, this, &MapCanvas::onDragRenderTick);
    }
    m_dragRenderTimer->start();
}

void MapCanvas::endPan()
{
    if (m_dragRenderTimer)
        m_dragRenderTimer->stop();
    m_isPanning = false;
    m_isZooming = false;
    syncExtentFromView();
    emit extentChanged(m_extent);
    emit scaleChanged(scale());
    refresh();
}

void MapCanvas::onDragRenderTick()
{
    if (!m_isPanning || width() <= 0 || height() <= 0) {
        if (m_dragRenderTimer)
            m_dragRenderTimer->stop();
        return;
    }
    // Raster-only mid-drag refresh at the CURRENT drag extent. Deliberately
    // bypasses refreshLayerItems() (it bails while panning by design — the
    // scene overlay keeps its stale-buffer blit); mirrors fireRasterChannel's
    // shape. fetchCache is non-blocking on every raster layer (network gets /
    // worker-queue fills), and startRenderJob() is cancel-and-replace.
    const QSize vpSize(width(), height());
    for (OpenSWMMVisLayer *layer : std::as_const(m_layers)) {
        if (!layer->isRasterLayer() || !layer->isVisible())
            continue;
        layer->setViewportSize(vpSize.width(), vpSize.height());
        layer->fetchCache(m_extent, vpSize, m_canvasSRS);
    }
    startRenderJob();
}

bool MapCanvas::isPanning() const
{
    return m_isPanning;
}

// ---------------------------------------------------------------------------
// AR correction helper
// ---------------------------------------------------------------------------

MapExtent MapCanvas::arCorrectedExtent(const MapExtent &ext) const
{
    // A zero-width or zero-height request (a zoom drag along one pixel row or
    // column) is widened to the view aspect around its center below. A point,
    // inverted or non-finite extent is returned unchanged.
    const bool fittable = std::isfinite(ext.width()) && std::isfinite(ext.height()) &&
                          ext.width() >= 0.0 && ext.height() >= 0.0 &&
                          (ext.width() > 0.0 || ext.height() > 0.0);
    if (width() <= 0 || height() <= 0 || !fittable)
        return ext;

    double viewAspect = static_cast<double>(width()) / height();
    double extAspect = ext.width() / ext.height();
    double adjW = ext.width(), adjH = ext.height();

    if (viewAspect > extAspect)
        adjW = adjH * viewAspect;
    else
        adjH = adjW / viewAspect;

    double cx = ext.centerX(), cy = ext.centerY();
    return MapExtent(cx - adjW * 0.5, cy - adjH * 0.5, cx + adjW * 0.5, cy + adjH * 0.5);
}

// ---------------------------------------------------------------------------
// Sync extent from overlay view transform (used after smooth pan/zoom)
// ---------------------------------------------------------------------------

void MapCanvas::syncExtentFromView()
{
    // Derive extent from the overlay transform and canvas pixel dimensions.
    // Never use viewport()->rect() — the overlay view is hidden, so that rect
    // is stale on macOS and produces wrong (skewed) extents.
    const QTransform &t = m_overlayView->transform();
    const double s = t.m11();
    if (s < 1e-12)
        return;

    const double xMin = -t.dx() / s;
    const double yMax = t.dy() / s;
    const double xMax = xMin + (double)width() / s;
    const double yMin = yMax - (double)height() / s;

    if (xMin < xMax && yMin < yMax) {
        m_extent = MapExtent(xMin, yMin, xMax, yMax);
        m_requestedExtent = m_extent;
    }
}

// ---------------------------------------------------------------------------
// Smooth pan: translate overlay and update m_previewTransform for raster buffer
// ---------------------------------------------------------------------------

void MapCanvas::translateViewBy(int dx, int dy)
{
    // Smooth-pan path: translate m_extent in map coordinates so paintEvent's
    // QGraphicsScene::render() picks up the new source rect on every mouse-move,
    // not just at gesture end.
    if (!m_extent.isValid() || width() <= 0 || height() <= 0)
        return;

    const double mapPerPxX = m_extent.width() / static_cast<double>(width());
    const double mapPerPxY = m_extent.height() / static_cast<double>(height());

    // dx > 0 means cursor moved right → user is dragging the map right → the
    // visible window shifts left in map-space → xMin/xMax decrease.
    // dy > 0 means cursor moved down  → window shifts up in map-space → yMin/yMax increase.
    const double mapDx = -dx * mapPerPxX;
    const double mapDy = dy * mapPerPxY;

    m_extent = MapExtent(m_extent.xMin() + mapDx, m_extent.yMin() + mapDy, m_extent.xMax() + mapDx,
                         m_extent.yMax() + mapDy);
    m_requestedExtent = m_extent;

    // Keep the overlay view transform in sync so any code that still queries
    // it (overviewMap, hit-testing) sees the live position.
    applyExtentToOverlay();

    // Emit live so the status-bar coordinates and scale update during the drag.
    emit extentChanged(m_extent);
    emit scaleChanged(scale());

    update(); // repaint immediately for smooth gesture
}

// ---------------------------------------------------------------------------
// Zoom around a viewport pixel position
// ---------------------------------------------------------------------------

void MapCanvas::zoomAroundCursor(double factor, const QPoint &viewportPos)
{
    if (qFuzzyIsNull(factor) || qFuzzyCompare(factor, 1.0))
        return;

    m_isZooming = true;

    // Compute the scene point under the cursor directly from the stored transform
    // matrix, bypassing mapToScene() which adds internal scrollbar values that
    // can be non-zero even with ScrollBarAlwaysOff, causing the anchor to drift.
    const QTransform &cur = m_overlayView->transform();
    const double oldS = cur.m11();
    const double oldDx = cur.dx();
    const double oldDy = cur.dy();
    const double sceneX = (viewportPos.x() - oldDx) / oldS;
    const double sceneY = (viewportPos.y() - oldDy) / oldS;

    const double newS = qBound(1e-9, oldS * factor, 1e6);
    const double newDx = viewportPos.x() - sceneX * newS;
    const double newDy = viewportPos.y() - sceneY * newS;

    // Predict and pre-expand the scene rect
    const double vpW = width();
    const double vpH = height();
    QRectF futureVisible((0.0 - newDx) / newS, (0.0 - newDy) / newS, vpW / newS, vpH / newS);
    ensureOverlaySceneRectCovers(futureVisible);

    m_overlayView->setTransform(QTransform(newS, 0.0, 0.0, newS, newDx, newDy));

    update();

    syncExtentFromView();
    m_isZooming = false;

    emit extentChanged(m_extent);
    emit scaleChanged(scale());
    refresh();
}

// ---------------------------------------------------------------------------
// Scale bar + coordinate display (painted in widget coordinates)
// ---------------------------------------------------------------------------

double MapCanvas::metresPerPixel() const
{
    if (width() <= 0 || !m_extent.isValid() || m_extent.width() <= 0)
        return 1.0;

    const double mapp = m_extent.width() / static_cast<double>(width()); // CRS units / pixel

    if (!m_canvasSRS)
        return mapp;

    // A local CRS is at its own linear unit: "Local (ft)" is in feet. The untitled one's unit is
    // meters, so its units stay raw.
    if (m_canvasSRS->isProjected() || m_canvasSRS->isLocal())
        return mapp * m_canvasSRS->linearUnitsToMetres();

    if (m_canvasSRS->isGeographic()) {
        // Convert longitude-degrees/pixel → meters/pixel at the center latitude.
        // d = R · |Δλ| · cos(φ)  where R is the WGS-84 semi-major axis.
        constexpr double R = 6378137.0;
        const double lat = qDegreesToRadians(m_extent.centerY());
        return mapp * (M_PI / 180.0) * R * std::abs(std::cos(lat));
    }

    return mapp; // unknown CRS — raw units
}

void MapCanvas::renderScaleBar(QPainter &painter) const
{
    const int margin = 10;

    if (width() <= 0 || !m_extent.isValid() || m_extent.width() <= 0)
        return;

    const int maxLen = m_scaleBarSettings->maxBarLength();
    const double mpp = metresPerPixel(); // meters per screen pixel (CRS-aware)
    // rawCRS = true only for the generic "Untitled (Local)" fallback where the
    // unit is unknown. Auto-generated local CRS ("Local (ft)" / "Local (m)")
    // has a meaningful linearUnitsToMetres() factor — treat it as real so the
    // scale bar shows proper distances instead of "X units".
    const bool rawCRS =
        !m_canvasSRS || (m_canvasSRS->isLocal() &&
                         m_canvasSRS->description() == QStringLiteral("Untitled (Local)"));

    // Choose the 1/2/5 length in the display unit before converting to meters.
    const double barMetres = m_scaleBarSettings->niceMetres(maxLen * mpp, rawCRS);
    if (barMetres <= 0.0 || mpp <= 0.0)
        return;

    int barPixels = static_cast<int>(std::round(barMetres / mpp));
    if (barPixels < 2)
        barPixels = 2;

    const QRect area = decorationRect();
    int barX, barY;
    switch (m_scaleBarSettings->position()) {
    case ScaleBarSettings::BottomRight:
        barX = area.right() + 1 - margin - barPixels;
        barY = area.bottom() + 1 - margin - 6;
        break;
    case ScaleBarSettings::TopLeft:
        barX = area.left() + margin;
        barY = area.top() + margin + 20;
        break;
    case ScaleBarSettings::TopRight:
        barX = area.right() + 1 - margin - barPixels;
        barY = area.top() + margin + 20;
        break;
    default: // BottomLeft
        barX = area.left() + margin;
        barY = area.bottom() + 1 - margin - 6;
        break;
    }

    painter.setPen(m_scaleBarSettings->pen());
    painter.drawLine(barX, barY, barX + barPixels, barY);
    painter.drawLine(barX, barY - 4, barX, barY + 4);
    painter.drawLine(barX + barPixels, barY - 4, barX + barPixels, barY + 4);

    painter.setFont(m_scaleBarSettings->font());
    painter.drawText(barX, barY - 6, m_scaleBarSettings->formatLabel(barMetres, rawCRS));
}

void MapCanvas::renderTerrainLabel(QPainter &painter) const
{
    if (!m_terrainZ.has_value())
        return;

    const QString text =
        m_terrainUnit.isEmpty()
            ? QStringLiteral("Z: %1").arg(*m_terrainZ, 0, 'f', 3)
            : QStringLiteral("Z: %1 %2").arg(*m_terrainZ, 0, 'f', 3).arg(m_terrainUnit);

    painter.setFont(QFont(QStringLiteral("sans-serif"), 9));
    const QFontMetrics fm(painter.font());
    const int textW = fm.horizontalAdvance(text);
    const int textH = fm.height();

    // Position the bubble 14 px right and 28 px above the cursor.
    const int margin = 4;
    int bx = m_lastMousePxX + 14;
    int by = m_lastMousePxY - 28;

    // Clamp so the label never overflows the canvas edges.
    bx = qBound(margin, bx, width() - textW - 2 * margin);
    by = qBound(textH + margin, by, height() - margin);

    const QRect bg(bx - margin, by - textH, textW + 2 * margin, textH + margin);
    painter.fillRect(bg, QColor(255, 255, 220, 220));
    painter.setPen(QColor(80, 80, 0));
    painter.drawRect(bg);
    painter.setPen(Qt::black);
    painter.drawText(bx, by, text);
}

void MapCanvas::renderCoordinates(QPainter &painter, double mapX, double mapY) const
{
    QString text = QStringLiteral("X: %1  Y: %2").arg(mapX, 0, 'f', 5).arg(mapY, 0, 'f', 5);
    if (m_terrainZ.has_value())
        text += QStringLiteral("  Z: %1").arg(*m_terrainZ, 0, 'f', 3);

    painter.setFont(QFont(QStringLiteral("sans-serif"), 9));
    QFontMetrics fm(painter.font());
    int textW = fm.horizontalAdvance(text);
    int textH = fm.height();
    const QRect area = decorationRect();
    int x = area.right() + 1 - textW - 12;
    int y = area.bottom() + 1 - 8;

    painter.fillRect(x - 3, y - textH, textW + 6, textH + 4, QColor(255, 255, 255, 180));
    painter.setPen(Qt::black);
    painter.drawText(x, y, text);
}

#include "mapcanvas.moc"
