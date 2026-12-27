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
#include "scene/meshbed.h"
#include "scene/meshpick.h"

#include <QFutureWatcher>
#include "scene/terraindisplaymodel.h" // QPointer<TerrainDisplayModel> needs the complete type

#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QPointer>
#include <QStringList>
#include <QWidget>

#include <map>
#include <memory>
#include <optional>
#include <vector>

class MapCanvas;
class OpenSWMMVisMapTool;
class SWMMModelLayer;
class SWMMResultsLayer;
class SWMM2DMeshLayer;
class SWMM2DResultsLayer;
class QQuickWidget;
class QTimer;
template <typename T> class QPromise;
class UnitSystem;

namespace OpenSWMM::Render
{
struct FlowParticleFrame;
} // namespace OpenSWMM::Render

namespace openswmmvis::ui
{
class OnlineTerrainPrompt;
class PlanLockChip;
class ViewControlsOverlay;
class ViewReadout;
} // namespace openswmmvis::ui

namespace openswmmvis::scene
{

class GeoFrame;
class GlobeSceneItem;
class ModelMarker;
struct MeshArrowsSnapshot;
struct MeshStreaksSnapshot;
struct MeshColorsSnapshot;
struct MeshFieldsSnapshot;
struct MeshLabelsSnapshot;
struct MeshLocatorBands;
struct MeshLocatorSnapshot;
struct MeshSelectionSnapshot;
struct MeshSnapshot;
struct MeshTopology;       // S5a
struct MeshValuesSnapshot; // S3
struct MeshVerticesSnapshot;
struct MeshViewSampling;
struct NetworkSnapshot;
struct ParticlesSnapshot;
struct PlacedMeshLabel;
struct ResultColorsSnapshot;
struct SurchargeSnapshot;
struct ExtrusionSnapshot;
struct ExtrusionValuesSnapshot;
struct CatchmentDecal;
struct PipeFullnessSnapshot;
struct WaterLevelsSnapshot;
struct WaterSnapshot;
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
    /*! \brief The network on the globe (P4a); null while hidden or without a model. */
    [[nodiscard]] std::shared_ptr<const NetworkSnapshot> network() const
    {
        return m_networkSnapshot;
    }
    /*! \brief P4.6d (R14): the shown GIS layers' lines and points on the globe; null for none. */
    [[nodiscard]] std::shared_ptr<const NetworkSnapshot> vectors() const { return m_vectors; }
    /*! \brief P5.3: the 2D mesh on the globe; null without a shown 2D results layer. */
    [[nodiscard]] std::shared_ptr<const MeshSnapshot> mesh() const { return m_meshSnapshot; }
    /*! \brief P5.3: the mesh's cell colors at the layer's current time; null without a mesh. */
    [[nodiscard]] std::shared_ptr<const MeshColorsSnapshot> meshColors() const
    {
        return m_meshColors;
    }
    /*! \brief Owner 2026-12-10: how many times the cells' colors were rebuilt (a row's repaint, a
     *  step); terrain tiles landing under the mesh re-place its vertices without one. For tests. */
    [[nodiscard]] quint64 meshColorBuilds() const { return m_meshColorBuilds; }
    /*! \brief Scalability S1 (2026-12-10): how many times the mesh's geometry was built. A
     *  layer's opacity, a layer hidden and shown again, and another layer removed or reordered
     *  build none; a burst of terrain tiles under the mesh builds one. For tests. */
    [[nodiscard]] quint64 meshGeometryBuilds() const { return m_meshGeometryBuilds; }
    /*! \brief Scalability S5a (2026-12-12): how many times the mesh's topology was read from its
     *  layer; a geometry build reads it once for the cells and the locator it starts. For tests. */
    [[nodiscard]] quint64 meshTopologyBuilds() const { return m_meshTopologyBuilds; }
    /*! \brief Scalability S2 (2026-12-11): the per-pixel cell locator drawing the cells on the
     *  ground (meshlocator.h), built once per geometry and relief, never per terrain tile; null
     *  at the bed or without a mesh. */
    [[nodiscard]] std::shared_ptr<const MeshLocatorSnapshot> meshLocator() const
    {
        return m_meshLocator;
    }
    /*! \brief S2: the ground's height band under each of the locator's leaves, rebuilt as the
     *  terrain tiles under the mesh land; null without a locator. */
    [[nodiscard]] std::shared_ptr<const MeshLocatorBands> meshLocatorBands() const
    {
        return m_meshBands;
    }
    /*! \brief S2: how many times the locator was built (a geometry, a relief); a burst of
     *  terrain tiles under the mesh builds none. For tests. */
    [[nodiscard]] quint64 meshLocatorBuilds() const { return m_meshLocatorBuilds; }
    /*! \brief S2: how many times the bands were built; a burst of tiles builds one. For tests. */
    [[nodiscard]] quint64 meshBandsBuilds() const { return m_meshBandsBuilds; }
    /*! \brief S2 (B3): a locator build is running off the GUI thread. For tests. */
    [[nodiscard]] bool meshLocatorPending() const { return m_meshLocatorPending; }
    /*! \brief S2 (B3): the last adopted locator was built off the GUI thread. For tests. */
    [[nodiscard]] bool meshLocatorBuiltOffGuiThread() const { return m_meshLocatorOffGui; }
    /*! \brief Scalability S5b (2026-12-12): the last adopted bare geometry was built off the GUI
     *  thread. For tests. */
    [[nodiscard]] bool meshGeometryBuiltOffGuiThread() const { return m_meshGeometryOffGui; }
    /*! \brief S5b: the last adopted geometry's topology was read off the GUI thread (a results
     *  layer's, under its hold: SWMM2DResultsLayer::holdGeometryFor). For tests. */
    [[nodiscard]] bool meshTopologyReadOffGuiThread() const { return m_meshTopologyOffGui; }
    /*! \brief D5-O1 (2026-12-23): the last adopted geometry was built from the topology its
     *  results layer's worker handed over before the layer's adoption, not from a read of the
     *  layer. For tests. */
    [[nodiscard]] bool meshGeometryFromHandOver() const { return m_meshFromHandOver; }
    /*! \brief S2 (Slice C): a bands build is running off the GUI thread. For tests. */
    [[nodiscard]] bool meshBandsPending() const { return m_meshBandsPending; }
    /*! \brief S2 (Slice C): the last adopted bands were built off the GUI thread. For tests. */
    [[nodiscard]] bool meshBandsBuiltOffGuiThread() const { return m_meshBandsOffGui; }
    /*! \brief S2 (Slice C): the last adopted locator came with its bands (built in its job, under
     *  a terrain). For tests. */
    [[nodiscard]] bool meshLocatorCameWithBands() const { return m_meshBandsWithLocator; }
    /*! \brief Scalability S5 (2026-12-12): the last adopted locator was started beside its
     *  bare geometry (by the geometry's job), not after the geometry landed. For tests. */
    [[nodiscard]] bool meshLocatorCameWithGeometry() const { return m_meshLocatorWithGeometry; }
    /*! \brief P5.3: which of the mesh's cells are highlighted; null without a mesh. */
    [[nodiscard]] std::shared_ptr<const MeshSelectionSnapshot> meshSelection() const
    {
        return m_meshSelection;
    }
    /*! \brief Phase D: the displays 2D draws per pixel, painted over the cells while the mesh is
     *  on the ground; null for none. */
    [[nodiscard]] std::shared_ptr<const MeshFieldsSnapshot> meshFields() const
    {
        return m_meshFields;
    }
    /*! \brief S3 (2026-12-12): the results' values of the step on the GPU (buildMeshValues): held
     *  while the mesh is on the ground and the layer's frame is a fast surface; null otherwise. */
    [[nodiscard]] std::shared_ptr<const MeshValuesSnapshot> meshValues() const
    {
        return m_meshValues;
    }
    /*! \brief Phase D, D4: the 2D results' value labels at the step; null for none. */
    [[nodiscard]] std::shared_ptr<const MeshLabelsSnapshot> meshLabels() const
    {
        return m_meshLabels;
    }
    /*! \brief P5.8a: the vertex markers the visible vertex rows draw in view; null for none. */
    [[nodiscard]] std::shared_ptr<const MeshVerticesSnapshot> meshVertices() const
    {
        return m_meshVertices;
    }
    /*! \brief P5.8b: the vector rows' arrows in view, on the water; null for none. */
    [[nodiscard]] std::shared_ptr<const MeshArrowsSnapshot> meshArrows() const
    {
        return m_meshArrows;
    }
    /*! \brief P5.8c: the flow streaks drawn, or null. */
    [[nodiscard]] std::shared_ptr<const MeshStreaksSnapshot> meshStreaks() const
    {
        return m_meshStreaks;
    }
    /*! \brief Particle Tracer: the shown trace layers' particles drawn; null without one. */
    [[nodiscard]] std::shared_ptr<const ParticlesSnapshot> particles() const { return m_particles; }
    /*! \brief P5.7d: the water over the 2D results' cells; null without its row shown. */
    [[nodiscard]] std::shared_ptr<const WaterSnapshot> water() const { return m_waterSnapshot; }
    /*!
     * \brief Scalability S5e (2026-12-13): the water shown was built beside its geometry, from
     *        the geometry job's topology (off the GUI thread), not in the view's pass.
     */
    [[nodiscard]] bool waterFromJob() const { return m_waterSnapshot && m_waterFromJob; }
    /*! \brief S5e: the water built beside the geometry shown has not landed yet. */
    [[nodiscard]] bool waterPending() const { return m_waterPending; }
    /*! \brief S5e: the waters geometry jobs were started to build. */
    [[nodiscard]] quint64 waterJobBuilds() const { return m_waterJobBuilds; }
    /*! \brief S5e: the waters the view's pass built (on the GUI thread). */
    [[nodiscard]] quint64 waterGuiBuilds() const { return m_waterGuiBuilds; }
    /*! \brief S5e: the water's levels of a step are being built (off the GUI thread). */
    [[nodiscard]] bool waterLevelsPending() const { return m_waterLevelsPending; }
    /*! \brief S5e: the levels jobs started. */
    [[nodiscard]] quint64 waterLevelsJobBuilds() const { return m_waterLevelsJobBuilds; }
    /*! \brief P5.7d: the water's levels at the layer's current time; null without water. */
    [[nodiscard]] std::shared_ptr<const WaterLevelsSnapshot> waterLevels() const
    {
        return m_waterLevels;
    }
    /*! \brief The network's result colors (P4.6a); null without a shown results layer. */
    [[nodiscard]] std::shared_ptr<const ResultColorsSnapshot> resultColors() const
    {
        return m_resultColors;
    }
    /*! \brief R40: the cones on the surcharged nodes; null without a shown results layer. */
    [[nodiscard]] std::shared_ptr<const SurchargeSnapshot> surcharge() const { return m_surcharge; }
    /*! \brief Pipe fullness (owner 2026-12-09): null without a shown results layer, its
     *         "Pipe fullness (3D)" row or the network at its inverts. */
    [[nodiscard]] std::shared_ptr<const PipeFullnessSnapshot> fullness() const
    {
        return m_fullness;
    }
    /*! \brief The subcatchments' prisms (owner 2026-12-09); null with the extrusion off. */
    [[nodiscard]] std::shared_ptr<const ExtrusionSnapshot> extrusion() const { return m_extrusion; }
    /*! \brief The prisms' heights and colors at the current step; null without prisms. */
    [[nodiscard]] std::shared_ptr<const ExtrusionValuesSnapshot> extrusionValues() const
    {
        return m_extrusionValues;
    }
    /*! \brief Owner 2026-12-10 (W): the subcatchments' ground decal; null while the kind is
     *         hidden or extruded. */
    [[nodiscard]] std::shared_ptr<const CatchmentDecal> catchments() const { return m_catchments; }
    /*! \brief W: the decal's colors at the step; null without the decal. */
    [[nodiscard]] std::shared_ptr<const MeshColorsSnapshot> catchmentColors() const
    {
        return m_catchmentColors;
    }
    /*! \brief The world frame. */
    [[nodiscard]] const GeoFrame *frame() const { return m_frame.get(); }
    /*! \brief The overlay that paints the active tool and the model marker. */
    [[nodiscard]] SceneOverlayWidget *sceneOverlay() const { return m_overlay; }
    /*! \brief The compass and mode row at the bottom right (spec section 2). */
    [[nodiscard]] ui::ViewControlsOverlay *viewControls() const { return m_viewControls; }
    /*! \brief The chip at the top center while plan view is locked (spec section 4). */
    [[nodiscard]] ui::PlanLockChip *planLockChip() const { return m_lockChip; }
    /*! \brief The question whether to show online terrain, at the top center. */
    [[nodiscard]] ui::OnlineTerrainPrompt *onlineTerrainPrompt() const { return m_onlinePrompt; }
    /*! \brief The ground drawn is or includes online terrain: its sources are credited. */
    [[nodiscard]] bool showsOnlineTerrain() const;
    /*! \brief Online terrain is the Ground, or fills it, but cannot be had: what it would show is
     *         the flat plane. */
    [[nodiscard]] bool onlineTerrainUnavailable() const;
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
     * \brief The displayed surface: the terrain, the 2D mesh's bed or the reference plane, with
     *        the datum (base height) and the exaggeration (datum round, owner 2026-12-09).
     */
    [[nodiscard]] const HeightField &heightField() const { return m_heightField; }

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
    /*!
     * \brief P4.8 (R29): with the network at its elevations, the node, link or gage drawn under the
     *        pixel (pickNetwork); nothing on the surface, where the picture is the 2D map's.
     *        P5.4 (R8): the 2D results layer's cell whose bed the ray meets ("Cell", the index),
     *        unless the network draws a feature under the pixel (owner 2026-12-09: buried or not,
     *        it wins), or a glyph drawn on the surface lies under the pixel (then nothing: the 2D
     *        tools' search decides, as on the surface).
     */
    [[nodiscard]] std::optional<MapSurfacePick> pickFeatureAt(const QPoint &pixel) const override;
    /*!
     * \brief Where the surface point at a canvas point shows, in logical pixels: nothing outside
     *        the view, behind the eye, beyond the horizon or behind the terrain (P4.3 labels).
     */
    [[nodiscard]] std::optional<QPointF> visiblePixel(double mapX, double mapY) const;
    /*!
     * \brief Where a scene point (x = mapX, y = -mapY) shows on the mesh as drawn, in logical
     *        pixels: the ground under it while the mesh lies on the ground, else its bed through
     *        the relief (as placedMeshLabels). Nothing behind the eye; not culled to the view.
     */
    [[nodiscard]] std::optional<QPointF> groundPixel(const QPointF &scene) const;
    /*!
     * \brief Where a scene point at \p meters of elevation shows through the relief, in logical
     *        pixels (the groundwater table under a profile marker). Nothing behind the eye.
     */
    [[nodiscard]] std::optional<QPointF> elevationPixel(const QPointF &scene, double meters) const;
    /*!
     * \brief Phase D, D4: meshLabels() placed as the view shows them now (placeMeshLabels), each
     *        point on the mesh as drawn (the ground under it while the mesh lies on the ground,
     *        else its bed): in the view, before the horizon, not behind the terrain.
     */
    [[nodiscard]] std::vector<PlacedMeshLabel> placedMeshLabels() const;
    /*! \brief The map scale denominator at the target: the canvas's, at the 3D view's pixels. */
    [[nodiscard]] double scaleDenominator() const;
    /*! \brief The document's model layer, or null. */
    [[nodiscard]] OpenSWMMVisLayer *modelLayer() const;
    /*! \brief The topmost visible results layer of the model, which colors the network (R11) and
     *        labels it (C5: the overlay reads it). */
    [[nodiscard]] SWMMResultsLayer *resultsLayer() const;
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
    void zoomToObject(const MapExtent &bounds, const MapExtent &framed) override;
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
    /*! \brief Owner 2026-12-09: a model kind's symbol changed (SWMMModelLayer::kindSymbolChanged):
     *         the network rebuilds (W: the subcatchments' decal with it). */
    void onModelSymbolChanged(const QString &routingId);

private:
    void rebuildFrame();
    void syncImagery();
    /*! \brief P3.5: the drape of a raster or GIS polygon layer, built at first sight and after
     *  invalidateDrape(); nothing for other layers or when there is nothing to draw. */
    std::optional<BasemapTileSource::Layer> drapeOf(OpenSWMMVisLayer *layer);
    /*! \brief P3.5: the layer's drape is rebuilt at the next sync, which drops the imagery. */
    void invalidateDrape(const OpenSWMMVisLayer *layer);
    /*! \brief Hands the terrain source the model's raster and the model's extent (P3). */
    void syncTerrain();
    /*! \brief Hands the item the model's exaggeration and base height (P3). */
    void syncRelief();
    /*!
     * \brief Datum (owner 2026-12-09): resolves the surface kind and the datum and hands them to
     *        the display model: the terrain's minimum with a terrain; else the lowest of the mesh
     *        bed and the network's inverts; 0 with neither. A kind change rebuilds the network.
     */
    void syncReference();
    /*! \brief Datum (owner 2026-12-09), syncReference's rule off a terrain: the lowest of a
     *  shown mesh's lowest bed \p meshLowest (+infinity: none) and the network's inverts; 0 with
     *  neither. */
    [[nodiscard]] double planeDatum(double meshLowest) const;
    /*!
     * \brief Owner 2026-12-10 (imagery on the Ground): tells the item whether the imagery drapes
     *        onto the mesh at its bed (the Ground is the mesh bed) and the bed's highest point.
     */
    void syncMeshBedGround();
    /*! \brief I3: the ground decal paints imagery on the mesh bed (the Ground the mesh bed, on
     *         the globe, with the bundled world or a draped layer): the mesh layer's flat fill
     *         yields to it. */
    [[nodiscard]] bool imageryOnTheBed() const;
    /*! \brief P4.9 (R30): hands the item the sun from the preferences. */
    void syncLighting();
    void watchLayer(OpenSWMMVisLayer *layer);
    /*! \brief P5.3: the 2D mesh's geometry, layer or frame changed: rebuilt at the next turn. */
    void invalidateMesh();
    /*! \brief Scalability S1: which layer draws the mesh may have changed (a visibility, an
     *  opacity, the layers' order): the colors and the flags are rebuilt, and the geometry only
     *  when rebuildMesh() finds another layer or another placement. */
    void invalidateMeshSource();
    /*! \brief Owner 2026-12-10 (M2): the terrain under the mesh, the relief or the surface kind
     *  moved it: its vertices are re-placed at the next turn; the same cells keep their colors. */
    void invalidateMeshPlacement();
    /*! \brief P5.3: the 2D results stepped or restyled: the cell colors are rebuilt. */
    void invalidateMeshColors();
    /*! \brief S3 (2026-12-12): the 2D results stepped (currentTimeChanged): with the values on
     *  the GPU and cell colors that hold nothing of the step, the values and the fields are
     *  refreshed and the colors kept; otherwise the colors are rebuilt as before. The layer's
     *  repaintRequested that follows a step in the same call is the step's, not a restyle. */
    void invalidateMeshStep();
    /*! \brief P5.3: the 2D results' highlighted cells changed: the selection flags are rebuilt. */
    void invalidateMeshSelection();
    /*! \brief P5.3: hands the item the mesh, color and selection snapshots of mesh2DLayer(). */
    void rebuildMesh();
    /*! \brief Scalability S2: after the geometry, the locator of the mesh on the ground (kept
     *  while the geometry and the relief are the same) and its bands (Slice C: the job's under
     *  a terrain, then fresh ones for the tiles landed meanwhile); none at the bed. S5a: a job
     *  takes \p topology, the geometry's, when given; else it reads the layer's. */
    void rebuildMeshLocator(SWMM2DResultsLayer *results, SWMM2DMeshLayer *mesh,
                            double metersPerUnit,
                            std::shared_ptr<const MeshTopology> topology = nullptr);
    /*! \brief S2 (B3): the worker's locator came back: adopted when the geometry and relief
     *  are still the ones it was built for, else built again for the current ones. */
    void onMeshLocatorReady();
    /*! \brief C-6 M2 (2026-12-25): a frame was rendered: a locator whose tables the GPU holds
     *  whole is kept as a slim copy (every whole copy dropped); a slim one the GPU lost the
     *  tables of (a device reset) is built again. */
    void onFrameRendered();
    /*! \brief S5e (2026-12-13): the water built beside the geometry shown came back: adopted
     *  while that geometry and the water row are shown, then published by the view's pass. */
    void onWaterReady();
    /*! \brief S5e (2026-12-13): a step's levels came back: shown with the water of the same
     *  results' cells; then the view's pass asks for the step shown, if another. */
    void onWaterLevelsReady();
    /*! \brief S5e: the levels shown go unless they fit \p water (the same results' cells). */
    void keepWaterLevelsFor(const WaterSnapshot &water);
    /*! \brief Scalability S5b: the worker's bare geometry came back: kept for rebuildMesh, which
     *  adopts it while it still is what is shown, else asks for the current one. */
    void onMeshGeometryReady();
    /*! \brief D5-O1 (2026-12-23): the shown results layer's worker handed over its topology
     *  before its adoption: the bare geometry, its locator and its water start from it (no read
     *  of the layer), in a slot of their own the passes for the still-empty layer leave alone. */
    void onMeshTopologyHandedOver();
    /*! \brief D5-O1: the geometry started from a handed-over topology came back: kept for
     *  rebuildMesh, which adopts it once the layer has adopted the same build. */
    void onMeshEarlyGeometryReady();
    /*! \brief S2 (B3): a burst of terrain tiles under the mesh settled (the drape timer): with a
     *  Locator geometry the leaves' bands are rebuilt and the markers re-placed, nothing else;
     *  with the prism geometry the mesh is re-placed as before. */
    void onDrapeSettled();
    /*! \brief S2 (B3): rebuilds the locator's bands from the terrain tiles now cached
     *  (Slice C: on the worker; invokable, so a test can ask while a build runs). */
    Q_INVOKABLE void invalidateMeshBands();
    /*! \brief S2 (Slice C): the locator's bands: under a terrain built off the GUI thread (they
     *  read the cached tiles: 385 ms at 6M cells with a lidar DEM's tiles), one build at a time,
     *  a request during one kept for the next; on the plane or the bed (the base, the leaves'
     *  own) built in place. Nothing without a locator. */
    void rebuildMeshBands();
    /*! \brief S2 (Slice C): the worker's bands came back: adopted while the locator is the one
     *  they belong to (another's job brings its own); a request kept meanwhile runs now. */
    void onMeshBandsReady();
    /*!
     * \brief P5.7d: hands the item \p results' water while its row is shown over the mesh the
     *        results draw (null: none): the surface follows the mesh's builds, a step rebuilds
     *        the levels only, a style edit the look.
     */
    void publishWater(SWMM2DResultsLayer *results);
    /*! \brief Whether \p results' "Groundwater table (3D)" row draws: shown, not transparent,
     *         and the results carry a water table. */
    [[nodiscard]] bool groundwaterTableShown(const SWMM2DResultsLayer *results) const;
    /*! \brief Whether the water's triangles are needed: the water's row or the table's draws. */
    [[nodiscard]] bool waterGeometryWanted(const SWMM2DResultsLayer *results) const;
    /*! \brief The table's levels at the step shown and its look, or none when \p on is false. */
    void publishGroundwaterTable(SWMM2DResultsLayer *results, bool on);
    /*!
     * \brief S5e (2026-12-14): holds \p results' frames to the whole mesh while the view shows
     *        them (SWMM2DResultsLayer::setRegionalSurfaceAllowed); the layer held before (null:
     *        none) fits regions for the 2D Canvas again.
     */
    void holdWholeSurface(SWMM2DResultsLayer *results);
    /*!
     * \brief P5.8c: one tick of the flow streaks: while the results drawing the mesh show
     *        streaks (the velocity row's, every other vector row's with them on), runs their
     *        particles the time since the last tick (when they move) and rebuilds the trails over
     *        the view's footprint; otherwise stops the streak timer and draws none.
     */
    void stepStreaks();
    /*! \brief Particle Tracer: a trace layer stepped, restyled, showed or hid, or a layer went:
     *         the particles are rebuilt with the mesh at the next turn. */
    void invalidateParticles();
    /*!
     * \brief Particle Tracer: hands the item the shown trace layers' particles of their current
     *        frames: on the water where it is drawn (the levels of the results the mesh is built
     *        from), else the terrain or the bed; null without a shown trace layer.
     */
    void publishParticles();
    /*! \brief P5.7d: the water's clock runs while the view is shown and the row animates. */
    void updateWaterClock();
    /*! \brief P5.7d: hands the item the water's time now. */
    void advanceWaterClock();
    /*!
     * \brief P5.7e (option B): with \p over, the item draws no cells, so the DEM and its imagery
     *        show under the water; else the cells' colors.
     */
    void setWaterOverTerrain(bool over);
    /*! \brief P5.3: the topmost visible 2D results layer, whose mesh the scene draws. */
    [[nodiscard]] SWMM2DResultsLayer *mesh2DLayer() const;
    /*! \brief P5.5 (R2): the topmost shown 2D mesh layer: drawn alone without results, its cell
     *         rows under them. */
    [[nodiscard]] SWMM2DMeshLayer *meshLayer2D() const;
    /*! \brief P5.5: meters per elevation unit of \p mesh: 1 for a mesh declared SI or a metric
     *         FLOW_UNITS, else 0.3048 (the network's rule). */
    [[nodiscard]] double meshMetersPerUnit(const SWMM2DMeshLayer &mesh) const;
    /*! \brief Owner 2026-12-10 (P6): a mesh cell under a pixel, with the layer it belongs to. */
    struct MeshSurfacePick {
        MeshPick pick;
        OpenSWMMVisLayer *layer = nullptr;
    };
    /*!
     * \brief Owner 2026-12-10 (P6): the cell whose drawn surface the ray through \p pixel meets,
     *        from the layer m_meshSnapshot was built from (the shown 2D results layer, else the 2D
     *        mesh layer alone) while that layer's cells still match the snapshot's; nothing without
     *        a mesh, or where the ray misses it.
     */
    [[nodiscard]] std::optional<MeshSurfacePick> pickMeshUnderPixel(const QPointF &pixel,
                                                                    const CameraView &view) const;
    /*! \brief P5.8: what the view sees of the mesh: extent() (scene y down) and the scale. */
    [[nodiscard]] MeshViewSampling meshSampling() const;
    /*! \brief The model's geometry or style changed: the network is rebuilt at the next turn. */
    void invalidateNetwork();
    /*! \brief A terrain tile landed: the network is rebuilt only when the heights under the model
     *        changed (TerrainTileSource::modelRevision), not for every tile a turn brings in. */
    void onTerrainTileReady();
    /*! \brief Hands the item the network and selection snapshots (P4a), and the result colors when
     *        they changed (P4.6a); nothing while hidden. */
    void rebuildNetwork();
    /*! \brief A results layer repainted, showed, hid or changed opacity: recolor next turn. */
    void invalidateResultColors();
    /*! \brief P4.6d: a GIS layer's features, style, selection or visibility changed: its lines
     *         and points are rebuilt at the next turn, the model's network is not. */
    void invalidateVectors();
    /*! \brief P4.6d: hands the item the GIS layers' lines and points when they are stale. */
    void rebuildVectors();
    void attachTool(OpenSWMMVisMapTool *tool);
    void detachTools();
    /*! \brief A tool that places or moves geometry offers the plan lock while the view shows, or
     *        takes it at once with the Lock Plan View While Editing preference (P4 sub-plan R8). */
    void offerPlanLock(OpenSWMMVisMapTool *tool);
    void updateCursor();
    void updateMarker();
    void restack();
    /*! \brief Tells the canvas which part of the map the view controls cover (the legend stays
     *         clear of it); none while the 2D map shows. */
    void updateControlsArea();
    void onCameraChanged();
    void followCanvas();
    bool navigate(QEvent *event);
    [[nodiscard]] OpenSWMMVisMapTool *attachedTool() const;
    [[nodiscard]] MapExtent modelExtent() const;
    /*! \brief The distance that fits \p extent, seen from \p heading (degrees from the canvas's
     *         north) at \p tilt (from straight down). */
    [[nodiscard]] double rangeToFit(const MapExtent &extent, double heading = 0.0,
                                    double tilt = 0.0) const;
    /*!
     * \brief Where to look (\p target, on the ground) and from how far (\p range), as the camera is
     *        turned now, for \p bounds and a margin to fill the view.
     * \return False when the bounds cannot be placed.
     */
    [[nodiscard]] bool viewOf(const MapExtent &bounds, Vec3d &target, double &range) const;

    MapCanvas *m_canvas = nullptr;
    MapSurfaceNotifier *m_notifier = nullptr;
    std::unique_ptr<GeoFrame> m_frame;
    SceneCameraModel *m_camera = nullptr;
    SceneNavigationController *m_navigation = nullptr;
    BasemapTileSource *m_imagery = nullptr;
    TerrainTileSource *m_terrain = nullptr;
    HeightField m_heightField; ///< P3: the displayed surface, read from m_terrain's cache.
    LayerMeshBed m_meshBed;    ///< Datum: the 2D mesh's bed, m_heightField's ground without a DEM.
    std::optional<double> m_networkLowest; ///< Datum: the model's lowest invert, meters.
    HeightField::SurfaceKind m_surfaceKind =
        HeightField::SurfaceKind::Reference; ///< The kind the network was last built for.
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
    bool m_networkResultsOnly = false; ///< R34: built for the results over the hidden model.
    std::shared_ptr<const NetworkSnapshot> m_networkSnapshot;
    std::shared_ptr<const NetworkSnapshot> m_vectors; ///< P4.6d: the GIS lines and points.
    bool m_vectorsDirty = true;                       ///< P4.6d: m_vectors is stale.
    std::shared_ptr<const ResultColorsSnapshot> m_resultColors;
    std::shared_ptr<const SurchargeSnapshot> m_surcharge;   ///< R40, built with the result colors.
    std::shared_ptr<const PipeFullnessSnapshot> m_fullness; ///< Built with the result colors.
    std::shared_ptr<const ExtrusionSnapshot> m_extrusion;   ///< Built with the network.
    std::shared_ptr<const ExtrusionValuesSnapshot> m_extrusionValues; ///< Every rebuildNetwork().
    std::shared_ptr<const CatchmentDecal> m_catchments;          ///< W: built with the network.
    std::shared_ptr<const MeshColorsSnapshot> m_catchmentColors; ///< W: every rebuildNetwork().
    // P5.3: the 2D mesh, its colors and its selection, rebuilt by rebuildMesh().
    QTimer *m_meshTimer = nullptr;   ///< Coalesces mesh, color and selection changes to one build.
    QTimer *m_streakTimer = nullptr; ///< P5.8c: 2D's 16 ms streak clock, while shown.
    std::optional<QPointF> m_rightClickAt; ///< Owner 2026-12-09: a right press not yet a drag.
    QElapsedTimer m_streakClock;           ///< P5.8c: since the last streak tick.
    /*! P5.8c (owner 2026-12-09): each animated row's last particle frame (null key: the
     *  velocity row's), drawn while a step's particles are still being made. */
    std::map<const QObject *, std::shared_ptr<const OpenSWMM::Render::FlowParticleFrame>>
        m_streakFrames;
    /// The terrain's drapeRevision() m_meshSnapshot was built on: the mesh sits on the terrain.
    quint64 m_meshTerrainRevision = 0;
    QTimer *m_drapeTimer = nullptr; ///< Re-places the mesh once a burst of tiles under it lands.
    bool m_meshDirty = true;
    /// Owner 2026-12-10: the next geometry build recolors the cells (invalidateMesh sets it;
    /// invalidateMeshPlacement, which re-places the vertices only, does not).
    bool m_meshRecolor = true;
    bool m_meshColorsDirty = true;
    bool m_meshStepDirty = false; ///< S3: the results stepped (invalidateMeshStep).
    /// S3: repaintRequested signals still to come from the step's own publish (the layer emits
    /// currentTimeChanged, then repaintRequested, in one call); cleared when control returns to
    /// the event loop, so a later repaint is a restyle.
    int m_meshStepRepaints = 0;
    bool m_imageryOnTheBed = false; ///< I3: what the mesh colors were last built for
    /// I3b: the Ground the imagery layers' surfaces were last resolved against (syncImagery);
    /// syncMeshBedGround schedules a sync when it changes.
    HeightField::SurfaceKind m_imageryGround = HeightField::SurfaceKind::Reference;
    QString m_imageryTerrain;      ///< I3b: the active terrain's path at that resolution.
    quint64 m_meshColorBuilds = 0; ///< Owner 2026-12-10: runs of the colors branch.
    quint64 m_meshGeometryBuilds = 0; ///< Scalability S1: buildMeshSnapshot() runs.
    quint64 m_meshTopologyBuilds = 0; ///< Scalability S5a: meshTopology() runs.
    quint64 m_meshLocatorBuilds = 0;  ///< Scalability S2: buildMeshLocator() runs.
    quint64 m_meshBandsBuilds = 0;    ///< S2: bands builds asked for (a job's start, or in place).
    bool m_meshSelectionDirty = true;
    /// P5.8: the vertex markers and the arrows; also set when the camera settles (the footprint
    /// and the scale may have moved).
    bool m_meshOverlaysDirty = true;
    std::shared_ptr<const MeshSnapshot> m_meshSnapshot;
    QPointer<QObject> m_meshSource; ///< The layer m_meshSnapshot was built from (P5.5).
    QPointer<SWMM2DResultsLayer> m_wholeSurface; ///< S5e: holdWholeSurface()'s layer.
    /*! Scalability S1: what places the mesh's vertices besides its own geometry. */
    struct MeshPlacementKey {
        int kind = -1; ///< HeightField::SurfaceKind.
        bool onGround = false;
        double exaggeration = 1.0;
        double baseHeight = 0.0;
        double metersPerUnit = 1.0;
        quint64 terrainRevision = 0;
        quint64 frameRevision = 0; ///< S5b: the canvas CRS's (a worker's job may span a change).
        bool operator==(const MeshPlacementKey &) const = default;
    };
    [[nodiscard]] MeshPlacementKey meshPlacementKey(double metersPerUnit) const;
    MeshPlacementKey m_meshKey; ///< Of m_meshSnapshot, or of m_meshParked while there is one.
    /// Scalability S1: the geometry of a layer that is hidden, not gone, kept for its return under
    /// the same placement (a build is seconds at millions of cells), until another layer's is built.
    std::shared_ptr<const MeshSnapshot> m_meshParked;
    QPointer<QObject> m_meshParkedSource;
    std::shared_ptr<const MeshColorsSnapshot> m_meshColors;
    std::shared_ptr<const MeshSelectionSnapshot> m_meshSelection;
    std::shared_ptr<const MeshFieldsSnapshot> m_meshFields;     ///< Phase D.
    std::shared_ptr<const MeshValuesSnapshot> m_meshValues;     ///< S3: the step's values.
    /// S2: the locator of m_meshSnapshot on the ground and the relief it was built with
    /// (exaggeration, base height, meters per unit); kept with a parked geometry.
    std::shared_ptr<const MeshLocatorSnapshot> m_meshLocator;
    std::shared_ptr<const MeshLocatorBands> m_meshBands;
    double m_meshLocatorExaggeration = 1.0;
    double m_meshLocatorBaseHeight = 0.0;
    double m_meshLocatorMetersPerUnit = 1.0;
    /// S2 (B3): the locator is built off the GUI thread (a worker-owned GeoFrame: PROJ is per
    /// thread). The job's identity: its result is adopted only if the geometry and relief still
    /// match; the watcher; whether the adopted build ran off the GUI thread (tests).
    struct MeshLocatorResult {
        std::shared_ptr<const MeshLocatorSnapshot> locator;
        std::shared_ptr<const MeshLocatorBands> bands; ///< Slice C: under a terrain, its bands.
        bool offGui = false;
    };
    struct MeshLocatorJob {
        quint64 geomRevision = 0;
        double exaggeration = 1.0;
        double baseHeight = 0.0;
        double metersPerUnit = 1.0;
    };
    MeshLocatorJob m_meshLocatorJob;
    QPointer<QObject> m_meshLocatorJobSource;
    /// S5b (2026-12-12): a bare geometry is built on a worker (a results layer's topology read
    /// there too, under its hold). The job's identity: its result is adopted only while the
    /// source, its geometry revision and the placement still match; the result waiting for it.
    struct MeshGeometryResult {
        std::shared_ptr<const MeshTopology> topology;
        std::shared_ptr<const MeshSnapshot> snapshot;
        bool topologyOffGui = false;
        bool snapshotOffGui = false;
        /// S5 (2026-12-12): its locator, started beside it from its topology (none when the
        /// one shown serves it); the geometry does not wait for it.
        QFuture<MeshLocatorResult> locator;
        /// S5e (2026-12-13): its water, started beside it from the same topology and relief
        /// (none when the results' water row was hidden at the job's start); the geometry does
        /// not wait for it.
        QFuture<std::shared_ptr<const WaterSnapshot>> water;
    };
    struct MeshGeometryJob {
        QPointer<QObject> source;
        quint64 geomRevision = 0;
        MeshPlacementKey key;
        bool operator==(const MeshGeometryJob &o) const
        {
            return source == o.source && geomRevision == o.geomRevision && key == o.key;
        }
    };
    /*! \brief S5b: starts the worker build of \p job's bare geometry. */
    void startMeshGeometry(SWMM2DResultsLayer *results, SWMM2DMeshLayer *mesh,
                           const MeshGeometryJob &job);
    /*! \brief S5b / D5-O1: the worker build of \p job's bare geometry from \p topology, or (when
     *  null) from \p results' topology read there under \p read, on \p relief (a worker's copy);
     *  its locator and its water are started beside it when wanted. */
    QFuture<MeshGeometryResult> runMeshGeometry(const SWMM2DResultsLayer *results,
                                                std::shared_ptr<QPromise<void>> read,
                                                std::shared_ptr<const MeshTopology> topology,
                                                const MeshGeometryJob &job, HeightField relief);
    /*! \brief D5-O1: the geometry started from a handed-over topology is not wanted: pending,
     *  it is kept for the close (keepMeshEarlyJob); landed, it goes. */
    void dropMeshEarly();
    /*! \brief D5-O1: keeps \p job, a dropped geometry started from a handed-over topology, until
     *  it is done: the destructor waits for it, then for its locator and its water. */
    void keepMeshEarlyJob(const QFuture<MeshGeometryResult> &job);
    QList<QFuture<MeshGeometryResult>> m_meshEarlyJobs; ///< keepMeshEarlyJob's, not yet done.
    /// D5-O1: the geometry started from a handed-over topology: its job (the layer's reserved
    /// revision), the layer's launch (sceneBuildGeneration()), and its result once landed.
    MeshGeometryJob m_meshEarlyJob;
    quint64 m_meshEarlyGeneration = 0;
    QFutureWatcher<MeshGeometryResult> *m_meshEarlyWatcher = nullptr;
    bool m_meshEarlyPending = false;
    std::optional<MeshGeometryResult> m_meshEarlyDone;
    /*! \brief S5 (2026-12-12): a locator job's work, on a worker: the locator of \p topology in
     *  a frame of its own (PROJ is per thread), with its bands under a terrain. */
    static MeshLocatorResult buildMeshLocatorJob(const MeshTopology &topology,
                                                 const SpatialReferenceSystem &srs,
                                                 const HeightField &relief, const QThread *gui);
    /*! \brief Owner 2026-12-12: keeps \p job, a locator started beside a geometry (2026-12-13:
     *  or one such a locator replaced on the watcher), until it is done: the destructor waits
     *  for every one still running (each may read this view's terrain). */
    void keepMeshLocatorJob(const QFuture<MeshLocatorResult> &job);
    QList<QFuture<MeshLocatorResult>> m_meshLocatorJobs; ///< keepMeshLocatorJob's, not yet done.
    /*! \brief S5e (2026-12-13): keeps \p job, a water started beside a geometry, until it is
     *  done: the destructor waits for every one still running (each reads the relief). */
    void keepWaterJob(const QFuture<std::shared_ptr<const WaterSnapshot>> &job);
    QList<QFuture<std::shared_ptr<const WaterSnapshot>>> m_waterJobs; ///< keepWaterJob's.
    QFutureWatcher<std::shared_ptr<const WaterSnapshot>> *m_waterWatcher = nullptr; ///< S5e.
    /// S5e: a step's levels (publishWater); the results layer it reads and the one of the levels
    /// shown (null when it goes).
    QFutureWatcher<std::shared_ptr<const WaterLevelsSnapshot>> *m_waterLevelsWatcher = nullptr;
    QPointer<QObject> m_waterLevelsJobOf;
    QPointer<QObject> m_waterLevelsOf;
    MeshGeometryJob m_meshGeometryJob;
    QFutureWatcher<MeshGeometryResult> *m_meshGeometryWatcher = nullptr;
    bool m_meshGeometryPending = false;
    QElapsedTimer m_meshRequestClock; ///< S5e E4: since the pending geometry was asked for.
    std::optional<MeshGeometryResult> m_meshGeometryDone;
    MeshGeometryJob m_meshGeometryDoneJob;
    quint64 m_frameRevision = 0; ///< S5b: rebuildFrame()'s count.
    QFutureWatcher<MeshLocatorResult> *m_meshLocatorWatcher = nullptr;
    bool m_meshLocatorPending = false;
    bool m_meshLocatorOffGui = false;
    bool m_meshLocatorWithGeometry = false;    ///< S5: meshLocatorCameWithGeometry().
    bool m_meshLocatorJobWithGeometry = false; ///< S5: the pending job is a geometry's.
    bool m_meshGeometryOffGui = false; ///< S5b: meshGeometryBuiltOffGuiThread().
    bool m_meshTopologyOffGui = false; ///< S5b: meshTopologyReadOffGuiThread().
    /// D5-O1: meshGeometryFromHandOver().
    bool m_meshFromHandOver = false;
    /// S2 (Slice C): under a terrain the bands are built off the GUI thread, one build at a
    /// time; a request during a build is kept for one more after it.
    struct MeshBandsResult {
        std::shared_ptr<const MeshLocatorBands> bands;
        bool offGui = false;
    };
    QFutureWatcher<MeshBandsResult> *m_meshBandsWatcher = nullptr;
    bool m_meshBandsPending = false;
    bool m_meshBandsAgain = false;
    bool m_meshBandsOffGui = false;
    bool m_meshBandsWithLocator = false;
    /// S2: SWMMVIS_MESH_GROUND=prism keeps the prism geometry on the ground (MeshPass keeps the
    /// prism decal with it); else the mesh on the ground carries no triangles (MeshGroundGeometry).
    bool m_prismGround = false;
    std::shared_ptr<const MeshLabelsSnapshot> m_meshLabels;     ///< Phase D, D4.
    std::shared_ptr<const MeshVerticesSnapshot> m_meshVertices; ///< P5.8a.
    std::shared_ptr<const MeshArrowsSnapshot> m_meshArrows;     ///< P5.8b.
    std::shared_ptr<const MeshStreaksSnapshot> m_meshStreaks;   ///< P5.8c.
    std::shared_ptr<const ParticlesSnapshot> m_particles;       ///< Particle Tracer.
    // P5.7d: the water over the 2D results, published by publishWater().
    std::shared_ptr<const WaterSnapshot> m_waterSnapshot;
    std::shared_ptr<const WaterLevelsSnapshot> m_waterLevels;
    // The groundwater table on the water's triangles: its levels and the step they were tried
    // for (a step without a table is not read again), and whether the results carry one.
    std::shared_ptr<const WaterLevelsSnapshot> m_groundwaterTable;
    const void *m_gwTableTriedOf = nullptr;
    int m_gwTableTriedTime = -2;
    quint64 m_gwTableTriedFrame = 0;
    quint64 m_gwTableTriedGeom = 0;
    mutable const void *m_gwHasOf = nullptr;
    mutable int m_gwHasGeneration = -1;
    mutable bool m_gwHas = false;
    quint64 m_waterMeshRevision = 0; ///< The mesh snapshot's revision m_waterSnapshot follows.
    bool m_waterFromJob = false;     ///< S5e: waterFromJob().
    bool m_waterPending = false;     ///< S5e: waterPending().
    quint64 m_waterJobBuilds = 0;    ///< S5e: waterJobBuilds().
    quint64 m_waterGuiBuilds = 0;    ///< S5e: waterGuiBuilds().
    bool m_waterLevelsPending = false;  ///< S5e: waterLevelsPending().
    quint64 m_waterLevelsJobBuilds = 0; ///< S5e: waterLevelsJobBuilds().
    QElapsedTimer m_waterLevelsClock;   ///< S5e E4: since the pending levels were asked for.
    bool m_waterAnimate = false;     ///< The row's animate, while the water is published.
    QTimer *m_waterTimer = nullptr;  ///< 30 Hz while the water's clock runs.
    QElapsedTimer m_waterClock;      ///< Since the clock last started.
    double m_waterTimeBase = 0.0;    ///< The water's time when m_waterClock started.
    double m_waterTime = 0.0;        ///< Seconds on the ripples' clock.
    bool m_resultColorsDirty = true;
    ui::ViewReadout *m_readout = nullptr;
    ui::PlanLockChip *m_lockChip = nullptr;
    ui::OnlineTerrainPrompt *m_onlinePrompt = nullptr;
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
