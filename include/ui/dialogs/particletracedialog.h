// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "map/tools/maptoolparticlerelease.h"
#include "output/particletracejob.h"
#include <QDialog>
#include <QPointer>
#include <functional>
#include <vector>

class MapCanvas;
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

/*! \brief Modeless Particle Tracer dialog, one per project window.
 *
 *  Collects the release geometry (map-drawn points, lines and polygons, the selected 2D cells,
 *  or every feature of a vector layer), the schedule, dispersion and tracking settings, and the
 *  arrival targets, then hands a ParticleTraceRequest to the project's ParticleTraceController.
 *  Geometry is converted to the results file's coordinates when it is added, so a later change
 *  of results layer only changes where the particles are released into.
 */
class ParticleTraceDialog final : public QDialog
{
    Q_OBJECT
public:
    static ParticleTraceDialog *showFor(SWMMVisProjectWindow *project,
                                        ::SWMM2DResultsLayer *results = nullptr);
    explicit ParticleTraceDialog(SWMMVisProjectWindow *project);
    ~ParticleTraceDialog() override;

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

public slots:
    void run();

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    struct Row {
        QString label;
        std::vector<ReleaseSource> sources;
    };
    void buildUi();
    void refreshLayers();
    void refreshTimes();
    void refreshSourceList();
    void refreshTargetList();
    void updateControls();
    void beginDrawing(MapToolParticleRelease::Shape shape);
    void endDrawing();
    void browseOutput();
    void setStatus(const QString &text, bool warning = false);
    [[nodiscard]] MapCanvas *canvas() const;
    /*! Converter from map coordinates in \p from to the results file's coordinates. */
    [[nodiscard]] std::function<QPointF(QPointF)>
    storedFrom(const class SpatialReferenceSystem *from) const;
    void appendRow(Row row);
    [[nodiscard]] QString resultsPath() const;
    [[nodiscard]] QString defaultOutputPath() const;

    QPointer<SWMMVisProjectWindow> m_project;
    /** The project's canvas; null once destroyed (a child the window deletes before this
     *  dialog, whose destructor must then leave it alone). */
    QPointer<MapCanvas> m_canvas;
    ParticleTraceController *m_controller = nullptr;
    QPointer<::SWMM2DResultsLayer> m_results;
    MapToolParticleRelease *m_tool = nullptr;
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
                   *m_elderT = nullptr, *m_schmidt = nullptr;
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
