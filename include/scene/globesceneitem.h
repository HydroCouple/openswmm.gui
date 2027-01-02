/**
 * @file      globesceneitem.h
 * @brief     The 3D scene's item in the Qt Quick scene graph: a QQuickRhiItem that runs GlobeRenderer.
 * @details   Plan section 4.3 and decision D4. The item draws into its own render target (automatic
 *            render target off): the item's color texture plus a D32F depth texture, reversed depth,
 *            as the P0 spike drew it. Pass 1 (Sync) copies the camera into the renderer while the GUI
 *            thread is held; the renderer never reads the camera model or a layer afterwards.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#ifndef OPENSWMMVIS_SCENE_GLOBESCENEITEM_H
#define OPENSWMMVIS_SCENE_GLOBESCENEITEM_H

#include "scene/globerenderer.h"
#include "scene/meshsnapshot.h" // WaterLook, held by value (P5.7d)
#include "scene/particlesnapshot.h"
#include "scene/terraindisplaymodel.h"

#include <QPointer>
#include <QQuickRhiItem>

#include <memory>

namespace openswmmvis::scene
{

class BasemapTileSource;
class TerrainTileSource;
class SceneCameraModel;

/*!
 * \class GlobeSceneItem
 * \brief Hosts GlobeRenderer in the scene graph; redraws when the camera or imagery changes.
 */
struct MeshColorsSnapshot;
struct MeshLocatorBands;
struct MeshLocatorSnapshot;
struct MeshSelectionSnapshot;
struct MeshSnapshot;
struct NetworkSnapshot;
struct ResultColorsSnapshot;
struct SelectionSnapshot;
struct SurchargeSnapshot;
struct ExtrusionSnapshot;
struct ExtrusionValuesSnapshot;
struct PipeFullnessSnapshot;

class GlobeSceneItem : public QQuickRhiItem
{
    Q_OBJECT

public:
    explicit GlobeSceneItem(QQuickItem *parent = nullptr);
    ~GlobeSceneItem() override;

    /*! \brief The camera to draw; not owned. */
    void setCamera(SceneCameraModel *camera);
    /*! \brief Where imagery comes from; not owned. Null draws the ocean shading only. */
    void setImageSource(BasemapTileSource *source);
    /*! \brief Where heights come from (P3); not owned. Null draws the ellipsoid. */
    void setHeightSource(TerrainTileSource *source);
    /*! \brief The terrain display (P3): exaggeration about the base height (R6), shading, opacity. */
    void setDisplay(const TerrainDisplayModel::Display &display, double baseHeight);
    /*! \brief What the renderer gets: R23's surface color is resolved (never invalid). */
    [[nodiscard]] const TerrainDisplayModel::Display &display() const { return m_display; }
    /*!
     * \struct Lighting
     * \brief P4.9 (R30): the sun, from the preferences (GlobeRenderer::FrameInput's terms).
     */
    struct Lighting {
        double sunAzimuth = 315.0;
        double sunAltitude = 45.0;
        double shadingStrength = 0.65;
        double brightness = 1.0; ///< R38: FrameInput::sunBrightness.
        bool operator==(const Lighting &o) const
        {
            return sunAzimuth == o.sunAzimuth && sunAltitude == o.sunAltitude &&
                   shadingStrength == o.shadingStrength && brightness == o.brightness;
        }
    };
    void setLighting(const Lighting &lighting);
    /*!
     * \brief Owner 2026-12-10 (imagery on the Ground): \p on while the Ground is the 2D mesh bed,
     *        so the renderer paints the ground's color and the tiles' imagery onto the mesh at its
     *        bed and its skirt (GlobeRenderer::FrameInput::meshBedGround); \p top the bed's
     *        highest displayed point.
     */
    void setMeshBedGround(bool on, double top);
    [[nodiscard]] bool meshBedGround() const { return m_meshBedGround; }
    [[nodiscard]] double meshBedTop() const { return m_meshBedTop; }
    /*!
     * \brief Owner 2026-12-12 (the layer tree's order counts): \p on while some imagery layer
     *        lies above the 2D mesh in the layer tree, so the renderer paints that imagery over
     *        the mesh after its cells draw (GlobeRenderer::FrameInput::imageryOverMesh).
     */
    void setImageryOverMesh(bool on);
    [[nodiscard]] bool imageryOverMesh() const { return m_imageryOverMesh; }
    [[nodiscard]] const Lighting &lighting() const { return m_lighting; }
    /*! \brief Flat frame grid spacing in canvas units; 0 draws none. */
    void setGridStep(double step);
    /*!
     * \brief The network to draw (P4a): an immutable snapshot, or null for none. Handed to the
     *        network pass in synchronize().
     */
    void setNetwork(std::shared_ptr<const NetworkSnapshot> network);
    /*! \brief Which of the network's features are selected, in the snapshot's feature order. */
    void setSelection(std::shared_ptr<const SelectionSnapshot> selection);
    /*! \brief P4.6d (R14): the GIS layers' lines and points (buildVectorSnapshot), drawn by a
     *         network pass of their own under the model's network; null for none. */
    void setVectors(std::shared_ptr<const NetworkSnapshot> vectors);
    /*! \brief The results' colors of the network's features (P4.6a); null keeps their own. */
    void setResultColors(std::shared_ptr<const ResultColorsSnapshot> colors);
    /*! \brief R40: the cones on the surcharged nodes; null draws none. */
    void setSurcharge(std::shared_ptr<const SurchargeSnapshot> surcharge);
    /*! \brief Pipe fullness (owner 2026-12-09): the water in the tubes, their see-through walls
     *         and the grade line over the crowns; null draws none. */
    void setFullness(std::shared_ptr<const PipeFullnessSnapshot> fullness);
    /*! \brief The subcatchments' prisms (owner 2026-12-09), or null for none. */
    void setExtrusion(std::shared_ptr<const ExtrusionSnapshot> extrusion);
    /*! \brief The prisms' heights and colors at the current step; null draws no prism. */
    void setExtrusionValues(std::shared_ptr<const ExtrusionValuesSnapshot> values);
    /*! \brief Owner 2026-12-10 (W): the subcatchments' ground decal (catchmentsnapshot.h), a
     *         mesh on the ground drawn by a MeshPass of its own; null for none. */
    void setCatchments(std::shared_ptr<const MeshSnapshot> catchments);
    /*! \brief W: the decal's fill colors and ring strokes; null draws none. */
    void setCatchmentColors(std::shared_ptr<const MeshColorsSnapshot> colors);
    /*! \brief P5.3: the 2D mesh to draw, or null for none; handed to the mesh pass in synchronize(). */
    void setMesh(std::shared_ptr<const MeshSnapshot> mesh);
    /*! \brief The mesh drawn in 3D, or null (none, or painted into the imagery: Mesh drape). */
    [[nodiscard]] std::shared_ptr<const MeshSnapshot> mesh() const { return m_mesh; }
    /*! \brief P5.3: the mesh's cell colors at the current step; null draws no cell. */
    void setMeshColors(std::shared_ptr<const MeshColorsSnapshot> colors);
    /*! \brief P5.3: which of the mesh's cells are highlighted; null for none. */
    void setMeshSelection(std::shared_ptr<const MeshSelectionSnapshot> selection);
    /*! \brief Scalability S2: the mesh's per-pixel cell locator (MeshPass::setLocator), drawing
     *         the cells on the ground; null leaves the prism. */
    void setMeshLocator(std::shared_ptr<const MeshLocatorSnapshot> locator);
    [[nodiscard]] std::shared_ptr<const MeshLocatorSnapshot> meshLocator() const
    {
        return m_meshLocator;
    }
    /*! \brief S2: the ground's height band under each of the locator's leaves; null for the
     *         leaves' own (MeshPass::setLocatorBands). */
    void setMeshLocatorBands(std::shared_ptr<const MeshLocatorBands> bands);
    [[nodiscard]] std::shared_ptr<const MeshLocatorBands> meshLocatorBands() const
    {
        return m_meshLocatorBands;
    }
    /*! \brief Phase D: the displays drawn per pixel over the mesh's cells; null for none. */
    void setMeshFields(std::shared_ptr<const MeshFieldsSnapshot> fields);
    [[nodiscard]] std::shared_ptr<const MeshFieldsSnapshot> meshFields() const
    {
        return m_meshFields;
    }
    /*! \brief S3 (2026-12-12): the results' values of the step the locator's field layers read
     *         (MeshPass::setValues); null for none. */
    void setMeshValues(std::shared_ptr<const MeshValuesSnapshot> values);
    [[nodiscard]] std::shared_ptr<const MeshValuesSnapshot> meshValues() const
    {
        return m_meshValues;
    }
    /*! \brief P5.7d: the water surface over the mesh, or null for none (the water pass's). */
    void setWater(std::shared_ptr<const WaterSnapshot> water);
    /*! \brief P5.7d: the water's levels at the current step; null draws no water. */
    void setWaterLevels(std::shared_ptr<const WaterLevelsSnapshot> levels);
    /*! \brief P5.7d: how the water looks (the row's style and opacity). */
    void setWaterLook(const WaterLook &look);
    /*! \brief P5.7d: seconds on the ripples' clock. */
    void setWaterTime(double seconds);
    /*! \brief The aquifer's water table on the water's triangles; null draws none. */
    void setGroundwaterTable(std::shared_ptr<const WaterLevelsSnapshot> table);
    /*! \brief How the water table looks (its row's style and opacity). */
    void setGroundwaterTableLook(const GroundwaterTableLook &look);
    [[nodiscard]] std::shared_ptr<const WaterLevelsSnapshot> groundwaterTable() const
    {
        return m_groundwaterTable;
    }
    [[nodiscard]] const GroundwaterTableLook &groundwaterTableLook() const
    {
        return m_groundwaterTableLook;
    }
    /*! \brief P5.8a: the mesh vertex markers (the overlay pass's), or null for none. */
    void setMeshVertices(std::shared_ptr<const MeshVerticesSnapshot> vertices);
    [[nodiscard]] std::shared_ptr<const MeshVerticesSnapshot> meshVertices() const
    {
        return m_meshVertices;
    }
    /*! \brief P5.8b: the velocity arrows (the overlay pass's), or null for none. */
    void setMeshArrows(std::shared_ptr<const MeshArrowsSnapshot> arrows);
    [[nodiscard]] std::shared_ptr<const MeshArrowsSnapshot> meshArrows() const
    {
        return m_meshArrows;
    }
    /*! \brief P5.8c: the flow streaks (the overlay pass's), or null for none. */
    void setMeshStreaks(std::shared_ptr<const MeshStreaksSnapshot> streaks);
    [[nodiscard]] std::shared_ptr<const MeshStreaksSnapshot> meshStreaks() const
    {
        return m_meshStreaks;
    }
    /*! \brief Particle Tracer: the trace layers' particles (the particle pass's), or null. */
    void setParticles(std::shared_ptr<const ParticlesSnapshot> particles);
    [[nodiscard]] std::shared_ptr<const ParticlesSnapshot> particles() const { return m_particles; }
    /*! \brief The cell colors the mesh pass draws (P5.7e: none while the water is drawn over
     *         the terrain). */
    [[nodiscard]] std::shared_ptr<const MeshColorsSnapshot> meshColors() const
    {
        return m_meshColors;
    }
    [[nodiscard]] std::shared_ptr<const WaterSnapshot> water() const { return m_water; }
    /*! \brief R40: what setSurcharge() last gave. */
    [[nodiscard]] std::shared_ptr<const SurchargeSnapshot> surcharge() const { return m_surcharge; }
    /*! \brief What setFullness() last gave. */
    [[nodiscard]] std::shared_ptr<const PipeFullnessSnapshot> fullness() const
    {
        return m_fullness;
    }
    /*! \brief What setExtrusion() last gave. */
    [[nodiscard]] std::shared_ptr<const ExtrusionSnapshot> extrusion() const { return m_extrusion; }
    /*! \brief What setExtrusionValues() last gave. */
    [[nodiscard]] std::shared_ptr<const ExtrusionValuesSnapshot> extrusionValues() const
    {
        return m_extrusionValues;
    }
    /*! \brief W: what setCatchments() last gave. */
    [[nodiscard]] std::shared_ptr<const MeshSnapshot> catchments() const { return m_catchments; }
    /*! \brief W: what setCatchmentColors() last gave. */
    [[nodiscard]] std::shared_ptr<const MeshColorsSnapshot> catchmentColors() const
    {
        return m_catchmentColors;
    }
    [[nodiscard]] std::shared_ptr<const WaterLevelsSnapshot> waterLevels() const
    {
        return m_waterLevels;
    }
    [[nodiscard]] const WaterLook &waterLook() const { return m_waterLook; }
    [[nodiscard]] double waterTime() const { return m_waterTime; }

    /*! \brief What the last rendered frame did. */
    [[nodiscard]] GlobeRenderer::Stats lastStats() const { return m_stats; }
    /*! \brief The network selection handed to the renderer (R34: none with the model hidden). */
    [[nodiscard]] std::shared_ptr<const SelectionSnapshot> selection() const { return m_selection; }
    /*! \brief P4.6d: the GIS lines and points handed to the renderer. */
    [[nodiscard]] std::shared_ptr<const NetworkSnapshot> vectors() const { return m_vectors; }
    /*! \brief Frames rendered so far. */
    [[nodiscard]] quint64 framesRendered() const { return m_frames; }

    /*!
     * \struct Uploads
     * \brief C-6 M2 (2026-12-25): what the passes hold on the GPU after the last rendered frame,
     *        for the view to drop its whole copies of what is up, or bring them back.
     */
    struct Uploads {
        quint64 locatorWhole = 0;      ///< The locator revision whose tables are whole on the GPU.
        quint64 locatorHeld = 0;       ///< The revision of the locator the pass was given.
        bool locatorWantsFull = false; ///< That locator is a slim copy the GPU lacks the tables of.
        quint64 waterWhole = 0;        ///< The water revision whose vertices are whole on the GPU.
        quint64 waterHeld = 0;         ///< The revision of the water the pass was given.
        bool waterWantsFull = false;   ///< That water is a slim copy the GPU lacks the vertices of.
    };
    /*! \brief C-6 M2: what the passes held after the last rendered frame. */
    [[nodiscard]] Uploads uploads() const { return m_uploads; }
    /*! \brief C-6 M2: for tests (offscreen views render no frames): stands for a frame's report,
     *         as if rendered: sets uploads() and emits frameRendered(). */
    void reportUploadsForTests(const Uploads &uploads);

signals:
    /*! \brief A frame was rendered; lastStats() describes it. */
    void frameRendered();

protected:
    QQuickRhiItemRenderer *createRenderer() override;

private:
    friend class GlobeItemRenderer;

    QPointer<SceneCameraModel> m_camera;
    QPointer<BasemapTileSource> m_source;
    QPointer<TerrainTileSource> m_heightSource;
    QMetaObject::Connection m_cameraConnection;
    QMetaObject::Connection m_sourceConnection;
    QMetaObject::Connection m_heightConnection;
    TerrainDisplayModel::Display m_display;
    Lighting m_lighting;
    double m_baseHeight = 0.0;
    bool m_meshBedGround = false; ///< Owner 2026-12-10: the Ground is the 2D mesh bed.
    double m_meshBedTop = 0.0;    ///< The bed's highest displayed point, meters.
    bool m_imageryOverMesh = false; ///< Owner 2026-12-12: a layer lies above the mesh in the tree.
    double m_gridStep = 0.0;
    std::shared_ptr<const NetworkSnapshot> m_network;
    std::shared_ptr<const SelectionSnapshot> m_selection;
    std::shared_ptr<const NetworkSnapshot> m_vectors; ///< P4.6d
    std::shared_ptr<const ResultColorsSnapshot> m_resultColors;
    std::shared_ptr<const SurchargeSnapshot> m_surcharge; ///< R40
    std::shared_ptr<const PipeFullnessSnapshot> m_fullness;
    std::shared_ptr<const ExtrusionSnapshot> m_extrusion;
    std::shared_ptr<const ExtrusionValuesSnapshot> m_extrusionValues;
    std::shared_ptr<const MeshSnapshot> m_catchments;            ///< W
    std::shared_ptr<const MeshColorsSnapshot> m_catchmentColors; ///< W
    std::shared_ptr<const MeshSnapshot> m_mesh;
    std::shared_ptr<const MeshColorsSnapshot> m_meshColors;
    std::shared_ptr<const MeshSelectionSnapshot> m_meshSelection;
    std::shared_ptr<const MeshFieldsSnapshot> m_meshFields; ///< Phase D.
    std::shared_ptr<const MeshValuesSnapshot> m_meshValues; ///< S3.
    std::shared_ptr<const MeshLocatorSnapshot> m_meshLocator;   ///< S2.
    std::shared_ptr<const MeshLocatorBands> m_meshLocatorBands; ///< S2.
    std::shared_ptr<const WaterSnapshot> m_water;
    std::shared_ptr<const WaterLevelsSnapshot> m_waterLevels;
    WaterLook m_waterLook;
    double m_waterTime = 0.0;
    std::shared_ptr<const WaterLevelsSnapshot> m_groundwaterTable;
    GroundwaterTableLook m_groundwaterTableLook;
    std::shared_ptr<const MeshVerticesSnapshot> m_meshVertices; ///< P5.8a.
    std::shared_ptr<const MeshArrowsSnapshot> m_meshArrows;     ///< P5.8b.
    std::shared_ptr<const MeshStreaksSnapshot> m_meshStreaks;   ///< P5.8c.
    std::shared_ptr<const ParticlesSnapshot> m_particles;       ///< Particle Tracer.
    GlobeRenderer::Stats m_stats;
    Uploads m_uploads; ///< C-6 M2.
    quint64 m_frames = 0;
};

} // namespace openswmmvis::scene

#endif // OPENSWMMVIS_SCENE_GLOBESCENEITEM_H
