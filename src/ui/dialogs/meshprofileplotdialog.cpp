/**
 * @file      meshprofileplotdialog.cpp
 * @brief     MeshProfile from a traced polyline, hosts a MeshProfilePlotWidget, and drives the
 *            animated depth column from the 2D results layer's frame changes (which the global
 *            AnimationController advances).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "core/swmmunits.h"
#include "ui/dialogs/meshprofileplotdialog.h"
#include "ui/theme/iconfactory.h"
#include "ui/dialogs/dialoglayoutpersistence.h"

#include "animation/animationcontroller.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmm2dresultslayer.h"
#include "map/mapcanvas.h"
#include "map/meshprofileoverlay.h"
#include "map/tools/maptoolprofilemarker.h"
#include "plot/meshprofileplotoptions.h"
#include "plot/groundwatersectionstyle.h"
#include "results/sigmacolumnmodel.h"
#include "plot/meshattributesource.h"
#include "ui/widgets/scalarpickerpopup.h"
#include "render/sublayers/groundwatertablesublayer.h"
#include "ui/widgets/groundwaterdisplaypopup.h"
#include "plot/meshprofileplotwidget.h"
#include "plot/meshprofilesampler.h"
#include "plot/meshprofiletrackswidget.h"
#include "plot/meshprofileserieseditor.h"
#include "map/spatialreferencesystem.h"
#include "scene/globeview.h"
#include <QEvent>
#include <QUuid>
#include <QScrollArea>
#include <QSplitter>
#include "swmmvisprojectwindow.h"
#include "core/unitsystem.h"

#ifdef HAVE_QPROPERTYMODEL
#include "ui/delegates/numberformatpropertydelegate.h"

#include <qpropertyitemdelegate.h>
#include <qpropertymodel.h>
#endif

#include <QActionGroup>
#include <QCursor>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QKeySequence>
#include <QLocale>
#include <QLabel>
#include <QPushButton>
#include <QToolBar>
#include <QToolButton>
#include <QTabWidget>
#include <QTreeView>
#include <QVBoxLayout>

namespace swmmunits = openswmmvis::core::units;

MeshProfilePlotDialog::MeshProfilePlotDialog(SWMM2DMeshLayer *mesh, SWMM2DResultsLayer *results,
                                             AnimationController *anim,
                                             const QVector<QPointF> &scenePolyline,
                                             SWMMVisProjectWindow *projectWindow, QWidget *parent)
    : openswmmvis::ui::PlotPanelView(parent), m_mesh(mesh), m_results(results), m_anim(anim),
      m_projectWindow(projectWindow), m_scenePolyline(scenePolyline)
{
    setWindowTitle(tr("2D Mesh Profile"));
    // Iteration 2 (D2) — naming wires the app-wide layout persistence.
    setObjectName(QStringLiteral("MeshProfilePlotDialog"));
    m_options = new MeshProfilePlotOptions(this);
    resize(900, 520);

    m_definition.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_definition.title = tr("2D section");
    m_definition.scenePolyline = m_scenePolyline;
    auto *sceneSrs = m_projectWindow && m_projectWindow->canvas()
                         ? m_projectWindow->canvas()->canvasSRS()
                         : (m_results ? m_results->srs() : (m_mesh ? m_mesh->srs() : nullptr));
    if (sceneSrs)
        m_definition.sceneCRS = sceneSrs->toWkt();
    // Existing terrain/water samples are expressed in mesh coordinate units.
    auto *units = m_projectWindow ? m_projectWindow->unitSystem() : UnitSystem::instance();
    m_mapUnitsPerMetre =
        m_results
            ? m_results->depthToMeshUnits()
            : ((m_mesh && m_mesh->meshUnitsSI()) || (units && units->isSI()) ? 1.0 : swmmunits::kMToFt);
    const double toMap = m_mapUnitsPerMetre;
    m_definition.elevationUnits =
        qAbs(toMap - swmmunits::kMToFt) < 1e-5 ? QStringLiteral("ft") : QStringLiteral("m");
    m_definition.horizontalUnits =
        sceneSrs ? sceneSrs->linearUnitsName() : m_definition.elevationUnits;
    if (m_results) {
        m_definition.primarySourceId = sourceId(m_results);
        m_definition.sources.append(
            {m_definition.primarySourceId,
             m_results->source() ? m_results->source()->sourcePath() : QString(),
             {}});
    } else if (m_mesh) {
        m_definition.primarySourceId = QStringLiteral("mesh:") + m_mesh->layerId();
        m_definition.sources.append({m_definition.primarySourceId, m_mesh->sourcePath(), {}});
    }
    buildLayout();
    setResultSources(m_results ? QList<SWMM2DResultsLayer *>{m_results.data()}
                               : QList<SWMM2DResultsLayer *>{});
    rebuildProfile();
    setupMapOverlay();

    // Animate the depth column off the 2D results layer's frame changes —
    // the global AnimationController advances the layer (for visible layers),
    // which emits currentTimeChanged / currentDateTimeChanged.
    if (m_results) {
        connect(m_results, &SWMM2DResultsLayer::currentDateTimeChanged, this,
                [this](const QDateTime &dt) { m_plot->setCurrentDateTime(dt); });
        // The temporal maximum is fitted by the layer, in the background when
        // its worker is on. Ask for it whenever frames arrive or change and
        // apply it when the layer reports it complete.
        connect(m_results, &SWMM2DResultsLayer::envelopeReady, this,
                &MeshProfilePlotDialog::applyEnvelope);
        connect(m_results, &SWMM2DResultsLayer::timeRangeChanged, this, [this] {
            // A replaced or lost source changes the stations themselves; new
            // frames on the same geometry only extend the maximum.
            if (m_results && m_profile.geometryRevision != m_results->geomRevision())
                rebuildProfile();
            else
                requestEnvelope();
        });
        connect(m_results, &SWMM2DResultsLayer::waterDisplayPolicyChanged, this,
                &MeshProfilePlotDialog::rebuildProfile);
        connect(m_results, &SWMM2DResultsLayer::currentTimeChanged, this, [this](int index) {
            if (!m_settingTimeFromAnimation && m_results && m_results->source())
                m_requestedTime = m_results->source()->simTimeAt(index);
            if (!isPlotActive())
                return;
            refreshCurrentDepths();
            // A replacement live frame may reduce the maximum without
            // extending the time range. Refresh that envelope as well.
            if (m_results->source() && m_results->source()->isLive())
                requestEnvelope();
        });

        // Drive our own layer from the global animation clock so the profile
        // animates even when the layer is hidden. The canvas only advances
        // VISIBLE 2D layers per frame (swmmvis.cpp), so a profile on a hidden
        // layer would otherwise freeze. setCurrentSimTime snaps to the nearest
        // frame and re-emits currentTimeChanged (consumed above); it's a no-op
        // when the layer is already on that frame, so this can't double-work.
        if (m_anim) {
            connect(m_anim, &AnimationController::currentTimeChanged, this,
                    [this](const QDateTime &dt) {
                        m_requestedTime = dt;
                        if (!isPlotActive())
                            return; // caught up on tab activation
                        m_settingTimeFromAnimation = true;
                        m_seriesRefreshed = false;
                        if (m_results)
                            m_results->setCurrentSimTimeAsOf(dt);
                        m_settingTimeFromAnimation = false;
                        // A frame change above has refreshed the series already.
                        if (!m_seriesRefreshed)
                            refreshSectionSeries();
                    });
        }

        // Initial timestamp + depths for the frame already showing.
        if (auto *src = m_results->source()) {
            const int t = m_results->currentTimeIndex();
            if (t >= 0) {
                m_plot->setCurrentDateTime(src->simTimeAt(t));
                m_requestedTime = src->simTimeAt(t);
                refreshSectionSeries();
            }
        }
    }

    // Lifetime: drop external references before any project teardown begins.
    if (m_projectWindow) {
        connect(m_projectWindow, &SWMMVisProjectWindow::aboutToClose, this, [this] {
            if (m_anim)
                disconnect(m_anim.data(), nullptr, this, nullptr);
            if (m_results)
                disconnect(m_results.data(), nullptr, this, nullptr);
            m_contextValid = false;
            for (const auto &source : m_sectionSources)
                if (source)
                    disconnect(source.data(), nullptr, this, nullptr);
            m_sectionSources.clear();
            m_results.clear();
            m_mesh.clear();
            removeOverlay(); // detach from the scene before it's torn down
            close();
        });
    }
}

MeshProfilePlotDialog::~MeshProfilePlotDialog()
{
    removeOverlay();
    if (m_results)
        disconnect(m_results.data(), nullptr, this, nullptr);
    if (m_anim)
        disconnect(m_anim.data(), nullptr, this, nullptr);
}

void MeshProfilePlotDialog::buildLayout()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    auto *toolbar = new QToolBar(this);
    toolbar->setIconSize(QSize(20, 20));
    auto *actSelect = toolbar->addAction(
        openswmmvis::ui::IconFactory::icon(QStringLiteral("Select")), tr("Select"));
    auto *actZoomIn = toolbar->addAction(
        openswmmvis::ui::IconFactory::icon(QStringLiteral("ZoomIn")), tr("Zoom In"));
    auto *actZoomOut = toolbar->addAction(
        openswmmvis::ui::IconFactory::icon(QStringLiteral("ZoomOut")), tr("Zoom Out"));
    auto *actFit =
        toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Extent")), tr("Fit"));
    toolbar->addSeparator();
    auto *actPan =
        toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Move")), tr("Pan"));
    actSelect->setCheckable(true);
    actSelect->setChecked(true);
    actZoomIn->setCheckable(true);
    actZoomOut->setCheckable(true);
    actPan->setCheckable(true);
    actFit->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Home));
    actFit->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    auto *modeGroup = new QActionGroup(this);
    modeGroup->setExclusive(true);
    modeGroup->addAction(actSelect);
    modeGroup->addAction(actZoomIn);
    modeGroup->addAction(actZoomOut);
    modeGroup->addAction(actPan);
    toolbar->addSeparator();
    auto *actCells =
        toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("CellBoundaries")),
                           tr("Cell boundaries"));
    actCells->setCheckable(true);
    actCells->setObjectName(QStringLiteral("showCells"));
    actCells->setChecked(m_options->showCellBoundaries());
    actCells->setToolTip(tr("Show mesh-cell edge crossings as dots on the ground line"));
    toolbar->addSeparator();
    auto *actMapMarker =
        toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("ProfileMarker")),
                           tr("Marker on map and 3D"));
    m_markerAction = actMapMarker;
    actMapMarker->setProperty("noLayoutPersistence", true);
    actMapMarker->setCheckable(true);
    actMapMarker->setChecked(true); // shown from the start, as the section's marker always was
    actMapMarker->setObjectName(QStringLiteral("showMapMarker"));
    actMapMarker->setToolTip(tr("Show or hide the marker on the map and in the 3D view"));
    if (auto *button = qobject_cast<QToolButton *>(toolbar->widgetForAction(actMapMarker)))
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    // Dragging takes the map tool, so it is asked for on its own.
    m_dragAction = toolbar->addAction(tr("Drag"));
    m_dragAction->setObjectName(QStringLiteral("dragMapMarker"));
    m_dragAction->setProperty("noLayoutPersistence", true);
    m_dragAction->setCheckable(true);
    m_dragAction->setToolTip(tr("Drag the marker along the section on the map or in the 3D view. "
                                "While this is on, map clicks away from the section do nothing."));
    // The water table, the saturation shading and its color bar, styled in a popup.
    m_gwButton = new QToolButton(toolbar);
    m_gwButton->setObjectName(QStringLiteral("groundwaterDisplay"));
    m_gwButton->setIcon(openswmmvis::ui::IconFactory::icon(QStringLiteral("GroundwaterTable")));
    m_gwButton->setText(tr("Groundwater \u25BE"));
    m_gwButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_gwButton->setAutoRaise(true);
    m_gwButton->setToolTip(tr("Water table, degree-of-saturation shading and color bar"));
    toolbar->addWidget(m_gwButton);
    // Any result, groundwater quantity or attribute as a track under the section.
    m_scalarButton = new QToolButton(toolbar);
    m_scalarButton->setObjectName(QStringLiteral("addScalar"));
    m_scalarButton->setIcon(openswmmvis::ui::IconFactory::icon(QStringLiteral("AddScalar")));
    m_scalarButton->setText(tr("Add scalar \u25BE"));
    m_scalarButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_scalarButton->setAutoRaise(true);
    m_scalarButton->setToolTip(
        tr("Plot any surface result, groundwater quantity or attribute along the section"));
    toolbar->addWidget(m_scalarButton);
    toolbar->addSeparator();
    auto *actOptions =
        toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("ChartProperties")),
                           tr("Display Options…"));
    auto *actSectionSettings =
        toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("ResultSources")),
                           tr("Section settings"));
    // Match the 1D profile's named, persisted show/hide toolbar actions.
    actSectionSettings->setObjectName(QStringLiteral("showSectionSettings"));
    actSectionSettings->setToolTip(tr("Show or hide section title, series, styles and samples"));
    actSectionSettings->setCheckable(true);
    actSectionSettings->setChecked(false);
    root->addWidget(toolbar);

    // The plot above its scalar tracks, in a splitter so their heights can be traded (as in the
    // 1D profile). Neither pane collapses; the tracks scroll in their own pane when they outgrow
    // it, and the plot takes extra height when the panel grows.
    m_figure = new QWidget(this);
    m_figure->setAccessibleName(tr("Elevation and scalar section figure"));
    auto *figureLayout = new QVBoxLayout(m_figure);
    figureLayout->setContentsMargins(0, 0, 0, 0);
    m_figureSplit = new QSplitter(Qt::Vertical, m_figure);
    m_figureSplit->setObjectName(QStringLiteral("sectionFigureSplitter"));
    m_plot = new MeshProfilePlotWidget(m_figureSplit);
    m_plot->setOptions(m_options);
    m_plot->setGroundwaterStyle(GroundwaterSectionStyle::shared());
    m_figureSplit->addWidget(m_plot);
    m_tracksPane = new QScrollArea(m_figureSplit);
    m_tracksPane->setWidgetResizable(true);
    m_tracksPane->setFrameShape(QFrame::NoFrame);
    m_tracksPane->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_tracks = new MeshProfileTracksWidget;
    m_tracksPane->setWidget(m_tracks);
    m_figureSplit->addWidget(m_tracksPane);
    m_figureSplit->setCollapsible(0, false);
    m_figureSplit->setCollapsible(1, false);
    m_figureSplit->setStretchFactor(0, 1);
    m_figureSplit->setStretchFactor(1, 0);
    figureLayout->addWidget(m_figureSplit);
    root->addWidget(m_figure, /*stretch=*/1);
    connect(m_figureSplit, &QSplitter::splitterMoved, this, [this] { m_tracksPaneDragged = true; });
    auto *sectionSettings = new QWidget(this);
    sectionSettings->setObjectName(QStringLiteral("sectionSettings"));
    auto *sectionLayout = new QVBoxLayout(sectionSettings);
    sectionLayout->setContentsMargins(0, 0, 0, 0);
    buildSectionControls(sectionLayout);
    root->addWidget(sectionSettings);
    sectionSettings->setVisible(actSectionSettings->isChecked());
    connect(actSectionSettings, &QAction::toggled, sectionSettings, &QWidget::setVisible);
    connect(m_plot, &MeshProfilePlotWidget::viewRangeChanged, m_tracks,
            &MeshProfileTracksWidget::setViewRange);
    // The tracks' zoom and pan move the plot, whose range then comes back to the tracks above.
    connect(m_tracks, &MeshProfileTracksWidget::viewRangeRequested, m_plot,
            &MeshProfilePlotWidget::setVisibleXRange);
    connect(m_plot, &MeshProfilePlotWidget::leftMarginChanged, m_tracks,
            &MeshProfileTracksWidget::setLeftMargin);
    connect(m_plot, &MeshProfilePlotWidget::rightMarginChanged, m_tracks,
            &MeshProfileTracksWidget::setRightMargin);
    // One popup, from the toolbar button or from a click on the color bar.
    const auto popup = [this] {
        if (!m_gwPopup)
            m_gwPopup = new GroundwaterDisplayPopup(GroundwaterSectionStyle::shared(),
                                                    /*alongPipes=*/false, this);
        return m_gwPopup.data();
    };
    connect(m_gwButton, &QToolButton::clicked, this, [this, popup] {
        popup()->popUpBelow(m_gwButton);
    });
    connect(m_plot, &MeshProfilePlotWidget::groundwaterSettingsRequested, this,
            [popup] { popup()->popUpAt(QCursor::pos()); });
    connect(m_scalarButton, &QToolButton::clicked, this, [this] {
        if (!m_scalarPopup) {
            m_scalarPopup = new ScalarPickerPopup(this);
            connect(m_scalarPopup, &ScalarPickerPopup::toggled, this,
                    &MeshProfilePlotDialog::toggleScalar);
        }
        // The aquifer's inputs as they are now (they can be edited between opens).
        const bool had = bool(m_attributeSource);
        refreshAttributeSource();
        if (had != bool(m_attributeSource)) {
            refreshSourceChoices();
            refreshSectionSeries();
        }
        refreshScalarPicker();
        m_scalarPopup->popUpBelow(m_scalarButton);
    });
    connect(m_tracks, &MeshProfileTracksWidget::removeRequested, this,
            &MeshProfilePlotDialog::removeSeries);
    // The marker's drop to the water table follows the 3D table row.
    if (m_results && m_results->groundwaterTableSublayer())
        connect(m_results->groundwaterTableSublayer(), &OpenSWMM::Render::ISublayer::invalidated,
                this, [this] {
                    if (m_overlay && m_plot->hasCursor())
                        updateMarkerDetails(m_plot->cursorChainage());
                    repaintMapOverlay(QStringLiteral("groundwater-table-row"));
                });
    // The marker's drop to the water table follows the table's display.
    connect(GroundwaterSectionStyle::shared(), &GroundwaterSectionStyle::changed, this, [this] {
        if (m_overlay && m_plot->hasCursor())
            updateMarkerDetails(m_plot->cursorChainage());
        repaintMapOverlay(QStringLiteral("groundwater-style"));
    });
    connect(m_plot, &MeshProfilePlotWidget::cursorChainageChanged, m_tracks,
            &MeshProfileTracksWidget::setCursorChainage);
    connect(m_tracks, &MeshProfileTracksWidget::cursorChainageChanged, this,
            [this](double station) {
                m_plot->setCursorChainage(station);
                emit m_plot->cursorChainageChanged(station);
            });

    // Axis labels from the project unit system.
    auto *us = m_projectWindow ? m_projectWindow->unitSystem() : UnitSystem::instance();
    const QString unit = us ? us->lengthLabel() : QString();
    m_plot->setAxisLabels(unit.isEmpty() ? tr("Distance") : tr("Distance (%1)").arg(unit),
                          unit.isEmpty() ? tr("Elevation") : tr("Elevation (%1)").arg(unit));

    connect(actSelect, &QAction::triggered, this,
            [this] { m_plot->setMode(MeshProfilePlotWidget::Mode::Identify); });
    connect(actZoomIn, &QAction::triggered, this,
            [this] { m_plot->setMode(MeshProfilePlotWidget::Mode::ZoomIn); });
    connect(actZoomOut, &QAction::triggered, this,
            [this] { m_plot->setMode(MeshProfilePlotWidget::Mode::ZoomOut); });
    connect(actPan, &QAction::triggered, this,
            [this] { m_plot->setMode(MeshProfilePlotWidget::Mode::Pan); });
    connect(actFit, &QAction::triggered, this, [this] { m_plot->fitToExtent(); });
    connect(actCells, &QAction::toggled, this,
            [this](bool on) { m_options->setShowCellBoundaries(on); });
    connect(actMapMarker, &QAction::toggled, this, [this](bool on) {
        if (!on)
            m_dragAction->setChecked(false); // nothing to drag
        m_dragAction->setEnabled(on);
        if (m_overlay)
            m_overlay->setMarkerVisible(on);
        repaintMapOverlay(QStringLiteral("mesh-profile-marker-shown"));
    });
    connect(m_dragAction, &QAction::toggled, this, [this](bool on) { setMarkerToolActive(on); });
    connect(actOptions, &QAction::triggered, this, &MeshProfilePlotDialog::openDisplayOptions);
}

void MeshProfilePlotDialog::rebuildProfile()
{
    if (!m_mesh && !m_results) {
        m_profile = {};
        m_plot->setProfile(m_profile);
        refreshSectionSeries();
        return;
    }
    m_profile = MeshProfileSampler::buildMeshProfile(m_mesh.data(), m_results.data(),
                                                     m_scenePolyline, 0.0, false);
    const double toMap = m_results ? m_results->depthToMeshUnits() : m_mapUnitsPerMetre;
    const double toAxis = m_definition.elevationUnits == QLatin1String("ft") ? swmmunits::kMToFt : 1.0;
    m_verticalScale = toMap > 0 ? toAxis / toMap : 1.0;
    for (auto &sample : m_profile.samples) {
        sample.ground *= m_verticalScale;
        sample.depthNow *= m_verticalScale;
        sample.maxDepth *= m_verticalScale;
        sample.signedDepthNow *= m_verticalScale;
        sample.signedMaxDepth *= m_verticalScale;
    }
    for (auto &crossing : m_profile.crossings)
        crossing.ground *= m_verticalScale;
    m_rebuildingProfile = true;
    requestEnvelope(); // applied right here when it is already complete
    m_rebuildingProfile = false;
    refreshGroundwater();
    // Saved attribute tracks need the aquifer's inputs before the series are sampled.
    const bool had = bool(m_attributeSource);
    refreshAttributeSource();
    if (had != bool(m_attributeSource))
        refreshSourceChoices();
    refreshSectionSeries();
}

void MeshProfilePlotDialog::requestEnvelope()
{
    if (!m_results || !m_profile.exactWaterGeometry)
        return;
    // Complete already (always so without the worker): sample it now.
    // Otherwise the layer builds it and envelopeReady() applies it.
    if (m_results->envelopeComplete())
        applyEnvelope();
    else
        m_results->requestEnvelope();
}

void MeshProfilePlotDialog::applyEnvelope()
{
    if (!m_results || !m_profile.exactWaterGeometry ||
        m_profile.geometryRevision != m_results->geomRevision())
        return;
    MeshProfileSampler::applyMaximum(m_profile, m_results.data(), m_verticalScale);
    if (!m_rebuildingProfile)
        refreshSectionSeries();
}

void MeshProfilePlotDialog::plotActivationChanged(bool active)
{
    auto *canvas = m_projectWindow ? m_projectWindow->canvas() : nullptr;
    if (!active) {
        // The drag tool goes back with the tab; the marker keeps its shown state.
        if (m_dragAction)
            m_dragAction->setChecked(false);
        setMarkerToolActive(false);
        if (canvas && canvas->meshProfileOverlay() == m_overlay) {
            canvas->setMeshProfileOverlay(nullptr);
            repaintMapOverlay(QStringLiteral("mesh-profile-overlay-unbind"));
        }
        return;
    }
    if (canvas && m_overlay) {
        canvas->setMeshProfileOverlay(m_overlay);
        repaintMapOverlay(QStringLiteral("mesh-profile-overlay-bind"));
    }
    if (m_anim)
        m_requestedTime = m_anim->currentDateTime();
    if (m_results && m_requestedTime.isValid()) {
        m_settingTimeFromAnimation = true;
        m_results->setCurrentSimTimeAsOf(m_requestedTime);
        m_settingTimeFromAnimation = false;
        refreshCurrentDepths();
    }
    refreshSectionSeries();
}

void MeshProfilePlotDialog::refreshCurrentDepths()
{
    if (!m_results || m_profile.samples.isEmpty())
        return;
    if (m_profile.exactWaterGeometry && m_profile.geometryRevision != m_results->geomRevision()) {
        rebuildProfile();
        return;
    }
    QVector<double> depths, signedDepths;
    QVector<bool> hasSurface;
    const double scale = m_results->depthToMeshUnits() * m_verticalScale;
    for (auto &s : m_profile.samples) {
        s.signedDepthNow = m_profile.exactWaterGeometry
                               ? MeshProfileSampler::signedWaterDepth(m_results, s.displayTriIdx,
                                                                      s.boundaryTriIdx, s.scenePt) *
                                     scale
                               : m_results->depthAtCellInterp(s.triIdx, s.scenePt) * scale;
        s.depthNow = std::max(0.0, s.signedDepthNow);
        s.cellHasSurface = m_profile.exactWaterGeometry ? std::isfinite(s.signedDepthNow)
                                                        : m_results->cellHasSurface(s.triIdx);
        depths.push_back(s.depthNow);
        signedDepths.push_back(s.signedDepthNow);
        hasSurface.push_back(s.cellHasSurface);
    }
    m_plot->setCurrentDepths(depths, hasSurface, signedDepths);
    refreshGroundwater();
    refreshSectionSeries();
}

void MeshProfilePlotDialog::setupMapOverlay()
{
    if (!m_projectWindow || m_scenePolyline.size() < 2)
        return;
    IMapSurface *canvas = m_projectWindow->canvas();
    if (!canvas)
        return;

    // Persistent profile line on the map (cleared when this dialog closes).
    // Bound to the canvas, which paints it ABOVE the QSG flood-map mesh.
    m_overlay = new MeshProfileOverlay();
    m_overlay->setPolyline(m_scenePolyline);
    m_overlay->setMarkerVisible(!m_markerAction || m_markerAction->isChecked());
    if (isPlotActive())
        canvas->setMeshProfileOverlay(m_overlay);

    // Chart cursor → map arrow. setCursorChainage on the chart is display-only,
    // so this connection cannot echo back into the chart.
    connect(m_plot, &MeshProfilePlotWidget::cursorChainageChanged, this, [this](double chainage) {
        if (!m_overlay)
            return;
        m_overlay->setArrowChainage(chainage);
        updateMarkerDetails(chainage);
        repaintMapOverlay(QStringLiteral("mesh-profile-marker"));
    });

    // Map-drag tool → chart cursor (display-only; no echo).
    m_markerTool = new MapToolProfileMarker(canvas, this);
    m_markerTool->setOverlay(m_overlay);
    connect(m_markerTool, &MapToolProfileMarker::markerChainageChanged, this,
            [this](double chainage) {
                m_plot->setCursorChainage(chainage);
                m_tracks->setCursorChainage(chainage);
                updateMarkerDetails(chainage);
            });

    // Start the cursor mid-profile so the marker is immediately discoverable.
    const double mid = m_overlay->totalLength() * 0.5;
    m_plot->setCursorChainage(mid);
    m_overlay->setArrowChainage(mid);
    updateMarkerDetails(mid);
    repaintMapOverlay(QStringLiteral("mesh-profile-overlay"));
}

void MeshProfilePlotDialog::updateMarkerDetails(double chainage)
{
    if (!m_overlay)
        return;
    // The distance as the chart's axis gives it, in the project's length unit.
    auto *us = m_projectWindow ? m_projectWindow->unitSystem() : UnitSystem::instance();
    const QString unit = us ? us->lengthLabel() : QString();
    const QString number = QLocale().toString(chainage, 'f', m_overlay->totalLength() < 100.0 ? 1 : 0);
    m_overlay->setMarkerLabel(unit.isEmpty() ? number : number + QLatin1Char(' ') + unit);
    m_overlay->setMarkerWaterTable(markerWaterTableMetres(chainage));
}

void MeshProfilePlotDialog::refreshGroundwater()
{
    m_gwStations.clear();
    IMesh2DSource *source = m_results ? m_results->source() : nullptr;
    openswmmvis::results::SigmaColumnModel model(source);
    const bool has = source && model.hasGroundwater();
    if (m_gwButton) {
        m_gwButton->setEnabled(has);
        m_gwButton->setToolTip(has ? tr("Water table, degree-of-saturation shading and color bar")
                                   : tr("These results have no groundwater"));
    }
    if (has && !m_profile.samples.isEmpty()) {
        model.setElevationUnits(m_definition.elevationUnits);
        // The aquifer's saturated and residual water contents come from the model's cells.
        QPointer<SWMM2DMeshLayer> mesh = m_mesh;
        model.setParameters([mesh](int cell, double &thetaS, double &thetaR) {
            if (!mesh)
                return false;
            thetaS = mesh->groundwaterCellValue(cell, QByteArrayLiteral("gw.thetaS"));
            thetaR = mesh->groundwaterCellValue(cell, QByteArrayLiteral("gw.thetaR"));
            return std::isfinite(thetaS) && std::isfinite(thetaR);
        });
        QVector<int> cells;
        cells.reserve(m_profile.samples.size());
        for (const auto &s : m_profile.samples)
            cells.append(s.triIdx);
        const int frame = m_results->currentTimeIndex();
        QVector<openswmmvis::results::SigmaColumn> columns;
        if (model.read(cells, source->simTimeAt(frame), columns)) {
            m_gwStations.reserve(columns.size());
            for (int i = 0; i < columns.size(); ++i) {
                const auto &s = m_profile.samples[i];
                GroundwaterSection::Station station;
                station.chainage = s.chainage;
                station.breakBefore = s.breakBefore;
                station.column = columns[i];
                station.cell = s.triIdx;
                // The layers start on the ground the plot draws, not the cell's centre.
                station.column.ground = std::isfinite(s.ground) ? s.ground : openswmmvis::results::SigmaColumn::nan;
                m_gwStations.append(station);
            }
        }
    }
    m_plot->setGroundwater(m_gwStations);
    if (m_overlay && m_plot->hasCursor()) {
        m_overlay->setMarkerWaterTable(markerWaterTableMetres(m_plot->cursorChainage()));
        repaintMapOverlay(QStringLiteral("mesh-profile-groundwater"));
    }
}

double MeshProfilePlotDialog::markerWaterTableMetres(double chainage) const
{
    // The marker drops to the table while the 3D view shows it (and the profiles do).
    const auto *row = m_results ? m_results->groundwaterTableSublayer() : nullptr;
    if (!GroundwaterSectionStyle::shared()->showTable() || !row || !row->isVisible())
        return std::numeric_limits<double>::quiet_NaN();
    const double table = GroundwaterSection::tableAt(m_plot->drawnGroundwater(), chainage);
    return m_definition.elevationUnits == QLatin1String("ft") ? table * swmmunits::kFtToM : table;
}

void MeshProfilePlotDialog::repaintMapOverlay(const QString &reason)
{
    // Through the 3D view when the project has one: it repaints its overlay and the map.
    if (!m_projectWindow)
        return;
    IMapSurface *surface = m_projectWindow->globeView();
    if (!surface)
        surface = m_projectWindow->canvas();
    if (surface)
        surface->invalidate(IMapSurface::Overlay, reason);
}

void MeshProfilePlotDialog::setMarkerToolActive(bool on)
{
    if (!m_projectWindow || !m_markerTool)
        return;
    IMapSurface *canvas = m_projectWindow->canvas();
    if (!canvas)
        return;
    if (on) {
        if (!isPlotActive())
            return;
        if (canvas->activeTool() == m_markerTool)
            return;
        m_prevTool = canvas->activeTool();
        canvas->setActiveTool(m_markerTool);
    } else if (canvas->activeTool() == m_markerTool) {
        canvas->setActiveTool(m_prevTool ? m_prevTool.data() : nullptr);
    }
}

void MeshProfilePlotDialog::removeOverlay()
{
    if (m_projectWindow && m_projectWindow->canvas()) {
        IMapSurface *canvas = m_projectWindow->canvas();
        // Restore the canvas tool if we left the marker tool active.
        if (m_markerTool && canvas->activeTool() == m_markerTool)
            canvas->setActiveTool(m_prevTool ? m_prevTool.data() : nullptr);
        // Detach from the canvas (which repaints) before the overlay is freed —
        // but only when the binding is still ours. The canvas holds one overlay
        // slot, so a later trace (another profile dialog) may already have
        // displaced us; clearing then would erase ITS line off the map.
        if (canvas->meshProfileOverlay() == m_overlay) {
            canvas->setMeshProfileOverlay(nullptr);
            repaintMapOverlay(QStringLiteral("mesh-profile-overlay-remove"));
        }
    }
    if (m_markerTool)
        m_markerTool->setOverlay(nullptr);
    delete m_overlay; // not a QObject — manual delete after detaching
    m_overlay = nullptr;
}

void MeshProfilePlotDialog::openDisplayOptions()
{
    auto *dlg = new QDialog(this);
    dlg->setWindowTitle(tr("Profile Display Options"));
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowFlags(dlg->windowFlags() | openswmmvis::ui::stayAboveAppFlags());
    auto *lay = new QVBoxLayout(dlg);
    // Two tabs: this section's display options, and the groundwater style both profiles share.
    auto *tabs = new QTabWidget(dlg);
    tabs->setObjectName(QStringLiteral("displayOptionsTabs"));
    lay->addWidget(tabs, /*stretch=*/1);
    auto *tree = new QTreeView(tabs);
    tree->setAlternatingRowColors(true);
    tree->setEditTriggers(QAbstractItemView::AllEditTriggers);
    tabs->addTab(tree, tr("&Display"));
    auto *gwTree = new QTreeView(tabs);
    gwTree->setObjectName(QStringLiteral("groundwaterStyleTree"));
    gwTree->setAlternatingRowColors(true);
    gwTree->setEditTriggers(QAbstractItemView::AllEditTriggers);
    tabs->addTab(gwTree, tr("&Groundwater"));

#ifdef HAVE_QPROPERTYMODEL
    auto *pm = new QPropertyModel(dlg);
    auto *delegate = new openswmmvis::ui::NumberFormatPropertyDelegate(dlg);
    tree->setModel(pm);
    tree->setItemDelegate(delegate);
    tree->header()->setDefaultSectionSize(180);
    pm->setData(QVariant::fromValue<QObject *>(m_options));
    tree->expandAll();
    connect(m_options, &MeshProfilePlotOptions::changed, pm, [pm] { pm->refreshValues(); });
    GroundwaterSectionStyle *style = GroundwaterSectionStyle::shared();
    auto *gwModel = new QPropertyModel(dlg);
    gwTree->setModel(gwModel);
    gwTree->setItemDelegate(new QPropertyItemDelegate(dlg));
    gwTree->header()->setDefaultSectionSize(220);
    gwModel->setData(QVariant::fromValue<QObject *>(style));
    gwTree->expandAll();
    connect(style, &GroundwaterSectionStyle::changed, gwModel,
            [gwModel] { gwModel->refreshValues(); });
#else
    lay->addWidget(
        new QLabel(tr("Property editor unavailable (QPropertyModel not built in)."), dlg));
#endif

    auto *bb = new QDialogButtonBox(QDialogButtonBox::Close, dlg);
    connect(bb, &QDialogButtonBox::rejected, dlg, &QDialog::close);
    connect(bb, &QDialogButtonBox::accepted, dlg, &QDialog::close);
    lay->addWidget(bb);
    dlg->resize(440, 560);
    dlg->show();
}
