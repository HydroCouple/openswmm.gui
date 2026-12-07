/**
 * @file      globeview.h
 * @brief     The 3D Scene: a document's map view on the globe, an IMapSurface like MapCanvas.
 * @details   Plan sections 4.2 to 4.4, P2 sub-plan P2.4 and the owner's answer to reading R1 (3D
 *            default, 2D fallback). The document keeps its MapCanvas, which owns the layer list, the
 *            undo stack and the canvas CRS; the GlobeView is a child of the canvas that covers it,
 *            under the canvas's overlay widgets (wheel, legend, time, playback strip), so those stay
 *            where they are and nothing re-parents them. Shown, it covers the 2D map; hidden, the
 *            canvas shows through.
 *
 *            - The scene: a QQuickWidget holding a GlobeSceneItem (QQuickRhiItem), drawing the
 *              ellipsoid with the bundled world under the document's visible XYZ tile layers (R3)
 *              and its rasters, GIS polygons and subcatchment fills draped (P3.5), or the flat
 *              frame for a canvas without a CRS (R5).
 *            - Navigation (SceneNavigationController) works under every tool; the camera has one
 *              model (SceneCameraModel), which the view controls edit too.
 *            - Tools (R4): the canvas holds the active tool; while the globe is shown, a tool that
 *              becomes active is pointed at the globe (OpenSWMMVisMapTool::setCanvas), so its
 *              toMapCoords and toPixelCoords go through the camera, and it is pointed back at the
 *              canvas when the globe is hidden. SceneOverlayWidget paints it.
 *            - Pixel to map: the ray's hit on the ellipsoid (terrain in P3), in the canvas CRS; a
 *              pixel above the horizon gives the last hit, as plan section 4.2 has it.
 *            - surfaceWidget() is the canvas: tools find the project window as its parent and read
 *              its properties, and set their cursors on it; the GlobeView shows the canvas's cursor.
 *            - Until the camera is moved by hand or restored from the project, it follows the 2D
 *              canvas's extent in plan view (owner's answer to R6: plan view on the extent).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_GLOBEVIEW_H
#define OPENSWMMVIS_SCENE_GLOBEVIEW_H

#include "map/imapsurface.h"
#include "scene/basemaptilesource.h"
#include "scene/heightfield.h"
#include "scene/terraindisplaymodel.h" // QPointer<TerrainDisplayModel> needs the complete type

#include <QHash>
#include <QList>
#include <QPointer>
#include <QStringList>
#include <QWidget>

#include <memory>
#include <optional>

class MapCanvas;
class OpenSWMMVisMapTool;
class SWMMModelLayer;
class QQuickWidget;
class QTimer;
class UnitSystem;

namespace openswmmvis::ui
{
class PlanLockChip;
class ViewControlsOverlay;
class ViewReadout;
} // namespace openswmmvis::ui

namespace openswmmvis::scene
{

class GeoFrame;
class GlobeSceneItem;
class ModelMarker;
struct NetworkSnapshot;
class SceneCameraModel;
class SceneNavigationController;
class SceneOverlayWidget;
class TerrainTileSource;

/*!
 * \class GlobeView
 * \brief The 3D Scene of one document; see the file description.
 */
class GlobeView : public QWidget, public IMapSurface
{
    Q_OBJECT

public:
    static constexpr int kMarkerThresholdPixels = 24; ///< Model marker below this size (spec 10).

    /*! \brief The 3D Scene of \p canvas's document, as a child covering the canvas, hidden. */
    explicit GlobeView(MapCanvas *canvas);
    ~GlobeView() override;

    /*! \brief The document's canvas. */
    [[nodiscard]] MapCanvas *canvas() const { return m_canvas; }
    /*! \brief The camera model every control edits. */
    [[nodiscard]] SceneCameraModel *camera() const { return m_camera; }
    /*! \brief The navigation gestures. */
    [[nodiscard]] SceneNavigationController *navigation() const { return m_navigation; }
    /*! \brief The imagery source. */
    [[nodiscard]] BasemapTileSource *imagery() const { return m_imagery; }
    /*! \brief The scene item. */
    [[nodiscard]] GlobeSceneItem *sceneItem() const { return m_item; }
    /*! \brief The world frame. */
    [[nodiscard]] const GeoFrame *frame() const { return m_frame.get(); }
    /*! \brief The overlay that paints the active tool and the model marker. */
    [[nodiscard]] SceneOverlayWidget *sceneOverlay() const { return m_overlay; }
    /*! \brief The compass and mode row at the bottom right (spec section 2). */
    [[nodiscard]] ui::ViewControlsOverlay *viewControls() const { return m_viewControls; }
    /*! \brief The chip at the top center while plan view is locked (spec section 4). */
    [[nodiscard]] ui::PlanLockChip *planLockChip() const { return m_lockChip; }
    /*! \brief The scale bar, camera chip and attribution at the bottom left (spec section 5). */
    [[nodiscard]] ui::ViewReadout *readout() const { return m_readout; }

    /*! \brief The project's units, for the eye altitude; without them it is metric. */
    void setUnitSystem(UnitSystem *units);
    /*! \brief True unless the project's units are US customary. */
    [[nodiscard]] bool usesMetricUnits() const;

    /*! \brief The document's terrain display (P3): the view controls' Terrain button opens its
     *  popover, the height tiles sample its source, the relief follows its display values. */
    void setTerrainDisplay(TerrainDisplayModel *model);
    [[nodiscard]] TerrainDisplayModel *terrainDisplay() const { return m_terrainDisplay; }
    /*! \brief The height tiles the scene draws (P3). */
    [[nodiscard]] TerrainTileSource *terrain() const { return m_terrain; }

    /*!
     * \brief Plan view, unlocked, framed on \p extent (canvas CRS), as a document first opens.
     * \return False when the extent cannot be placed.
     */
    bool frameExtent(const MapExtent &extent);
    /*!
     * \brief True once the camera was moved by hand or restored; until then it follows the canvas's
     *        extent.
     */
    [[nodiscard]] bool isCameraOwned() const { return m_cameraOwned; }
    /*! \brief Marks the camera as set (a saved camera was restored). */
    void setCameraOwned() { m_cameraOwned = true; }
    /*! \brief True while the globe covers the canvas. */
    [[nodiscard]] bool isShownOverCanvas() const { return m_shown; }

    /*!
     * \brief Shows the globe over the canvas, or hides it so the canvas shows.
     * \details Retargets the active tool and moves the keyboard focus.
     */
    void setShownOverCanvas(bool shown);

    /*!
     * \brief The model's place for the marker (spec section 10).
     * \param name   Receives the model's name.
     * \param lonLat Receives its center, longitude and latitude in degrees.
     * \param pixel  Receives its center on screen.
     * \return True when the model is under kMarkerThresholdPixels on screen and in view.
     */
    bool modelMarker(QString &name, QPointF &lonLat, QPointF &pixel) const;
    /*! \brief Flies to frame the model. */
    void flyToModel();
    /*! \brief The marker's card. */
    [[nodiscard]] ModelMarker *markerCard() const { return m_marker; }

    /*!
     * \brief The scale bar's step and the flat frame's grid spacing: 1, 2 or 5 x 10^k canvas units
     *        near 100 px at the target.
     */
    [[nodiscard]] double gridStep() const;
    /*! \brief Logical pixels per canvas unit at the target. */
    [[nodiscard]] double pixelsPerCanvasUnit() const;
    /*! \brief The visible tile layers' names, bottom first (attribution). */
    [[nodiscard]] QStringList imageryNames() const { return m_imageryNames; }

    // ── IMapSurface ──────────────────────────────────────────────────────────
    [[nodiscard]] QWidget *surfaceWidget() const override;
    [[nodiscard]] MapSurfaceNotifier *notifier() const override { return m_notifier; }
    void toMapCoords(int px, int py, double &mapX, double &mapY) const override;
    void toPixelCoords(double mapX, double mapY, int &px, int &py) const override;
    [[nodiscard]] const QList<OpenSWMMVisLayer *> &layers() const override;
    [[nodiscard]] MapUndoStack *undoStack() const override;
    [[nodiscard]] SpatialReferenceSystem *canvasSRS() const override;
    [[nodiscard]] MapExtent extentInCanvasCRS(const OpenSWMMVisLayer *layer,
                                              const MapExtent &nativeExtent) const override;
    [[nodiscard]] MapExtent layerExtentInCanvasCRS(const OpenSWMMVisLayer *layer) const override;
    [[nodiscard]] MapExtent extent() const override;
    void setExtent(const MapExtent &extent, bool pushUndo = true) override;
    bool zoomToExtent(const MapExtent &canvasExtent) override;
    bool zoomToSelection(const OpenSWMMVisLayer *onlyLayer = nullptr) override;
    void zoomOut(double factor = 2.0) override;
    void zoomAroundCursor(double factor, const QPoint &viewportPos) override;
    void translateViewBy(int dx, int dy) override;
    void beginPan() override {}
    void endPan() override {}
    void invalidate(DirtyChannels channels, const QString &reason = QString()) override;
    void flashSelection() override;
    [[nodiscard]] OpenSWMMVisMapTool *activeTool() const override;
    void setActiveTool(OpenSWMMVisMapTool *tool) override;
    void setProfilePathOverlay(ProfilePathOverlay *overlay) override;
    [[nodiscard]] MeshProfileOverlay *meshProfileOverlay() const override;
    void setMeshProfileOverlay(MeshProfileOverlay *overlay) override;
    void selectOverlayStyle(QObject *style, const QString &title) override;

signals:
    /*! \brief The view moved; the chrome reads the camera again (coalesced). */
    void viewChanged();

protected:
    bool event(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;

private slots:
    void scheduleImagerySync();
    /*! \brief P3.5: a draped layer (the sender) changed its style, source or geometry. */
    void onDrapedLayerChanged();

private:
    void rebuildFrame();
    void syncImagery();
    /*! \brief P3.5: the drape of a raster, GIS polygon or model layer, built at first sight and
     *  after invalidateDrape(); nothing for other layers or when there is nothing to draw. */
    std::optional<BasemapTileSource::Layer> drapeOf(OpenSWMMVisLayer *layer);
    /*! \brief P3.5: the layer's drape is rebuilt at the next sync, which drops the imagery. */
    void invalidateDrape(const OpenSWMMVisLayer *layer);
    /*! \brief Hands the terrain source the model's raster and the model's extent (P3). */
    void syncTerrain();
    /*! \brief Hands the item the model's exaggeration and base height (P3). */
    void syncRelief();
    void watchLayer(OpenSWMMVisLayer *layer);
    /*! \brief The model's geometry or style changed: the network is rebuilt at the next turn. */
    void invalidateNetwork();
    /*! \brief A terrain tile landed: the network is rebuilt only when the heights under the model
     *        changed (TerrainTileSource::modelRevision), not for every tile a turn brings in. */
    void onTerrainTileReady();
    /*! \brief Hands the item the network and selection snapshots (P4a); nothing while hidden. */
    void rebuildNetwork();
    void attachTool(OpenSWMMVisMapTool *tool);
    void detachTools();
    void updateCursor();
    void updateMarker();
    void restack();
    void onCameraChanged();
    void followCanvas();
    bool navigate(QEvent *event);
    [[nodiscard]] OpenSWMMVisMapTool *attachedTool() const;
    [[nodiscard]] OpenSWMMVisLayer *modelLayer() const;
    [[nodiscard]] MapExtent modelExtent() const;
    [[nodiscard]] double rangeToFit(const MapExtent &extent) const;

    MapCanvas *m_canvas = nullptr;
    MapSurfaceNotifier *m_notifier = nullptr;
    std::unique_ptr<GeoFrame> m_frame;
    SceneCameraModel *m_camera = nullptr;
    SceneNavigationController *m_navigation = nullptr;
    BasemapTileSource *m_imagery = nullptr;
    TerrainTileSource *m_terrain = nullptr;
    HeightField m_heightField; ///< P3: the displayed surface, read from m_terrain's cache.
    QQuickWidget *m_quick = nullptr;
    GlobeSceneItem *m_item = nullptr;
    SceneOverlayWidget *m_overlay = nullptr;
    ModelMarker *m_marker = nullptr;
    QTimer *m_viewTimer = nullptr;
    QTimer *m_imageryTimer = nullptr;
    QTimer *m_networkTimer = nullptr; ///< Coalesces network and selection changes to one build.
    bool m_networkDirty = true;       ///< The network snapshot is stale (the selection may not be).
    quint64 m_networkTerrainRevision =
        0; ///< The terrain's modelRevision() the snapshot was built on.
    std::shared_ptr<const NetworkSnapshot> m_networkSnapshot;
    ui::ViewReadout *m_readout = nullptr;
    ui::PlanLockChip *m_lockChip = nullptr;
    ui::ViewControlsOverlay *m_viewControls = nullptr;
    QPointer<UnitSystem> m_units;
    QPointer<TerrainDisplayModel> m_terrainDisplay;
    QList<QPointer<OpenSWMMVisMapTool>> m_attached;
    QStringList m_imageryNames;
    struct Drape {
        quint64 revision = 0;                          ///< Handed out when built.
        std::optional<BasemapTileSource::Layer> layer; ///< Empty: nothing to draw.
    };
    QHash<const OpenSWMMVisLayer *, Drape> m_drapes; ///< P3.5: the draped layers' snapshots.
    quint64 m_drapeClock = 0;                        ///< Drape revisions handed out.
    mutable std::optional<MapExtent> m_extent;       ///< extent(), until the camera moves.
    mutable std::optional<MapExtent> m_modelExtent;  ///< modelExtent(), until the layers change.
    mutable double m_lastMapX = 0.0;
    mutable double m_lastMapY = 0.0;
    bool m_cameraOwned = false;
    bool m_shown = false;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_GLOBEVIEW_H
