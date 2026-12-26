// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "map/tools/maptoolparticlerelease.h"
#include "output/particletracejob.h"
#include <QPointer>
#include <QWidget>
#include <functional>
#include <memory>
#include <vector>

class MapCanvas;
class MapOverlay;
class OpenSWMMVisLayer;
class OpenSWMMVisMapTool;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class SWMM2DResultsLayer;
class SWMMVisProjectWindow;

namespace openswmmvis::particles
{
class ParticleTraceController;

/*! \brief Particle Tracer panel, one per project window, hosted by ParticleTraceDock.
 *
 *  Collects the release geometry (map-picked points, drawn lines and polygons, the selected 2D
 *  cells, or every feature of a vector layer), the schedule, dispersion and tracking settings,
 *  and the arrival targets, then hands a ParticleTraceRequest to the project's
 *  ParticleTraceController. Geometry is converted to the results file's coordinates when it is
 *  added, so a later change of results layer only changes where the particles are released into.
 *  The three draw buttons stay pressed while their shape is being drawn on the map; pressing one
 *  again, Enter or Esc on the map, or hiding the dock ends the drawing. Each geometry row has a
 *  check box: checked, the geometry is drawn on the map (2D and 3D, by a MapOverlay the panel
 *  binds to the canvas, whatever tool holds the map) and released from; unchecked, it stays
 *  listed but is neither, until Remove.
 */
class ParticleTracePanel final : public QWidget
{
    Q_OBJECT
public:
    explicit ParticleTracePanel(SWMMVisProjectWindow *project, QWidget *parent = nullptr);
    ~ParticleTracePanel() override;

    [[nodiscard]] SWMMVisProjectWindow *project() const { return m_project; }
    [[nodiscard]] ::SWMM2DResultsLayer *results() const;
    void setResults(::SWMM2DResultsLayer *results);

    /*! Add a shape in scene coordinates (x, -y of the canvas CRS), as the map tool emits it. */
    void addSceneShape(MapToolParticleRelease::Shape shape, const QVector<QPointF> &scenePoints);
    /*! Add the results layer's selected cells as one release geometry; false when none. */
    bool addSelectedCells();
    /*! Add every point, line and polygon feature of \p layer; returns how many it added. */
    int addLayerFeatures(OpenSWMMVisLayer *layer);
    /*! Add the results layer's selected cells as an arrival target; false when none. */
    bool addSelectedCellsAsTarget(const QString &name);
    void clearSources();

    /*! The request Run would send. */
    [[nodiscard]] ParticleTraceRequest request() const;
    [[nodiscard]] ParticleTraceController *controller() const { return m_controller; }
    [[nodiscard]] QString outputPath() const;
    void setOutputPath(const QString &path);
    /*! The map tool, active on the project's canvas while a shape is being drawn. */
    [[nodiscard]] MapToolParticleRelease *tool() const { return m_tool; }
    /*! The overlay drawing the checked rows on the map, bound to the project's canvas. */
    [[nodiscard]] MapOverlay *overlay() const;

public slots:
    void run();
    /*! Hand the map back to the tool that was active before drawing began. */
    void endDrawing();

private:
    struct Row {
        QString label;
        std::vector<ReleaseSource> sources;
        bool enabled = true; ///< checked: drawn on the map and released from
    };
    class ReleaseOverlay;
    void buildUi();
    void refreshLayers();
    void refreshTimes();
    void refreshSourceList();
    void refreshTargetList();
    /*! Rebuild the overlay's scene geometry from the rows (results coordinates to the canvas'). */
    void rebuildOverlay();
    void invalidateOverlay();
    void updateControls();
    void beginDrawing(MapToolParticleRelease::Shape shape);
    /*! Press the draw button of the shape being drawn, release the others. */
    void syncDrawButtons();
    void browseOutput();
    void setStatus(const QString &text, bool warning = false);
    [[nodiscard]] MapCanvas *canvas() const;
    /*! Converter from map coordinates in \p from to the results file's coordinates. */
    [[nodiscard]] std::function<QPointF(QPointF)>
    storedFrom(const class SpatialReferenceSystem *from) const;
    /*! Converter from the results file's coordinates to scene coordinates (x, -y, canvas CRS). */
    [[nodiscard]] std::function<QPointF(QPointF)> sceneFromStored() const;
    void appendRow(Row row);
    [[nodiscard]] QString resultsPath() const;
    [[nodiscard]] QString defaultOutputPath() const;

    QPointer<SWMMVisProjectWindow> m_project;
    /** The project's canvas; null once destroyed (the window deletes it before a panel the
     *  dock still holds, whose destructor must then leave it alone). */
    QPointer<MapCanvas> m_canvas;
    ParticleTraceController *m_controller = nullptr;
    QPointer<::SWMM2DResultsLayer> m_results;
    MapToolParticleRelease *m_tool = nullptr;
    std::unique_ptr<ReleaseOverlay> m_overlay; ///< bound to the canvas for the panel's life
    QPointer<OpenSWMMVisMapTool> m_previousTool;
    std::vector<Row> m_rows;
    std::vector<ArrivalTarget> m_targets;
    int m_nextSourceId = 1;
    bool m_outputEdited = false;
    QList<QPointer<::SWMM2DResultsLayer>> m_resultsLayers;
    QList<QPointer<OpenSWMMVisLayer>> m_vectorLayers;

    QComboBox *m_resultsCombo = nullptr;
    QLabel *m_resultsInfo = nullptr;
    QListWidget *m_sourceList = nullptr;
    QComboBox *m_layerCombo = nullptr;
    QPushButton *m_addPoints = nullptr, *m_addLine = nullptr, *m_addPolygon = nullptr,
                *m_addCells = nullptr, *m_addLayer = nullptr, *m_removeSource = nullptr;
    QComboBox *m_mode = nullptr;
    QDoubleSpinBox *m_startHours = nullptr, *m_durationHours = nullptr, *m_mass = nullptr,
                   *m_rate = nullptr;
    QLabel *m_startLabel = nullptr;
    QSpinBox *m_count = nullptr;
    QStackedWidget *m_massOrRate = nullptr;
    QComboBox *m_dispersion = nullptr;
    QStackedWidget *m_dispersionPages = nullptr;
    QDoubleSpinBox *m_longitudinal = nullptr, *m_transverse = nullptr, *m_elderL = nullptr,
                   *m_elderT = nullptr, *m_schmidt = nullptr, *m_fischerWidth = nullptr,
                   *m_fischerT = nullptr;
    QDoubleSpinBox *m_decayPerDay = nullptr, *m_maxLifeHours = nullptr, *m_maxStep = nullptr,
                   *m_dryDepth = nullptr;
    QCheckBox *m_decayStranded = nullptr;
    QSpinBox *m_stride = nullptr, *m_seed = nullptr;
    QListWidget *m_targetList = nullptr;
    QLineEdit *m_targetName = nullptr;
    QPushButton *m_addTarget = nullptr, *m_removeTarget = nullptr;
    QLineEdit *m_output = nullptr;
    QPushButton *m_run = nullptr, *m_cancel = nullptr;
    QLabel *m_status = nullptr;
};

} // namespace openswmmvis::particles
