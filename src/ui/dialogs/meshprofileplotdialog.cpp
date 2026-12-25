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
#include "layers/swmmmodellayer.h"
#include "project/savedprofiles.h"
#include "project/savedprofilebinding.h"
#include "project/profilesectionstore.h"
#include "project/modelannotations.h"
#include "plot/profilezoom.h"
#include "plot/groundwatersectionstyle.h"
#include "plot/profiledisplayrows.h"
#include "plot/profileelementmodel.h"
#include "ui/widgets/profiledisplaypanel.h"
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
#include <QHBoxLayout>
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
#include <cmath>
#include <QMessageBox>
#include <QMenu>
#include <QLineEdit>
#include <QInputDialog>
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
    // This tab's groundwater display starts as the shared default (see groundwaterStyle()).
    m_gwStyle = new GroundwaterSectionStyle(this);
    m_gwStyle->fromJson(GroundwaterSectionStyle::shared()->toJson());
    buildLayout();
    setResultSources(m_results ? QList<SWMM2DResultsLayer *>{m_results.data()}
                               : QList<SWMM2DResultsLayer *>{});
    rebuildProfile();
    setupMapOverlay();
    setupSavedProfile();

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
        // A live run's groundwater lands after its tick's depths are shown, and a layer that
        // already shows the frame only asks for a repaint then: read again when the results
        // moved without a frame change.
        connect(m_results, &SWMM2DResultsLayer::repaintRequested, this, [this] {
            const IMesh2DSource *source = m_results ? m_results->source() : nullptr;
            if (!source || !isPlotActive() || source->resultGeneration() == m_gwGeneration)
                return;
            refreshGroundwater();
            refreshSectionSeries();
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
    // Any result, groundwater quantity or attribute as a track under the section (at the
    // Display panel's foot).
    m_scalarButton = new QToolButton(this);
    m_scalarButton->setObjectName(QStringLiteral("addScalar"));
    m_scalarButton->setIcon(openswmmvis::ui::IconFactory::icon(QStringLiteral("AddScalar")));
    m_scalarButton->setText(tr("Add scalar \u25BE"));
    m_scalarButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_scalarButton->setAutoRaise(true);
    m_scalarButton->setToolTip(
        tr("Plot any surface result, groundwater quantity or attribute along the section"));
    toolbar->addSeparator();
    // Save keeps the section in the project; once saved it follows its edits, and Revert returns
    // to the last Save.
    m_saveAction =
        toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Save")), tr("Save"));
    m_saveAction->setObjectName(QStringLiteral("saveProfile"));
    auto *saveMenu = new QMenu(this);
    m_saveAsNewAction = saveMenu->addAction(tr("Save as new…"));
    m_saveAsNewAction->setObjectName(QStringLiteral("saveProfileAsNew"));
    m_revertAction = saveMenu->addAction(tr("Revert to saved"));
    m_revertAction->setObjectName(QStringLiteral("revertProfile"));
    m_saveAction->setMenu(saveMenu);
    if (auto *button = qobject_cast<QToolButton *>(toolbar->widgetForAction(m_saveAction))) {
        button->setPopupMode(QToolButton::MenuButtonPopup);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    }
    m_savedListButton = new QToolButton(toolbar);
    m_savedListButton->setObjectName(QStringLiteral("savedProfilesButton"));
    m_savedListButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_savedListButton->setAutoRaise(true);
    m_savedListButton->setToolTip(
        tr("Open, rename, duplicate or delete the profiles saved in the project and the model"));
    toolbar->addWidget(m_savedListButton);
    toolbar->addSeparator();
    // The Display panel styles what the plot draws, one row per element; "All properties…" at
    // its foot keeps the full options tree.
    m_displayAction =
        toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("ChartProperties")),
                           tr("Display"));
    m_displayAction->setObjectName(QStringLiteral("showDisplayPanel"));
    m_displayAction->setCheckable(true);
    m_displayAction->setToolTip(tr("Show or hide the Display panel: what is drawn, and how"));
    if (auto *button = qobject_cast<QToolButton *>(toolbar->widgetForAction(m_displayAction)))
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    auto *actExport =
        toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("ExportImage")),
                           tr("Export"));
    actExport->setObjectName(QStringLiteral("exportProfile"));
    auto *exportMenu = new QMenu(this);
    auto *actExportImage = exportMenu->addAction(tr("Image…"));
    actExportImage->setObjectName(QStringLiteral("exportImage"));
    auto *actExportCsv = exportMenu->addAction(tr("CSV…"));
    actExportCsv->setObjectName(QStringLiteral("exportCsv"));
    actExport->setMenu(exportMenu);
    if (auto *button = qobject_cast<QToolButton *>(toolbar->widgetForAction(actExport))) {
        button->setPopupMode(QToolButton::InstantPopup);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    }
    // The section's title, series table and samples, opened from the Display panel's foot.
    auto *actSectionSettings =
        new QAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("ResultSources")),
                    tr("Series and samples"), this);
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
    m_plot->setGroundwaterStyle(m_gwStyle);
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
    m_displaySplit = new QSplitter(Qt::Horizontal, this);
    m_displaySplit->setObjectName(QStringLiteral("displaySplitter"));
    m_displaySplit->addWidget(m_figure);
    m_displayPanel = new ProfileDisplayPanel(m_displaySplit);
    m_displaySplit->addWidget(m_displayPanel);
    m_displaySplit->setCollapsible(0, false);
    m_displaySplit->setCollapsible(1, false);
    m_displaySplit->setStretchFactor(0, 1);
    m_displaySplit->setStretchFactor(1, 0);
    root->addWidget(m_displaySplit, /*stretch=*/1);
    m_displayPanel->setVisible(m_displayAction->isChecked());
    connect(m_displayAction, &QAction::toggled, m_displayPanel, &QWidget::setVisible);
    connect(m_figureSplit, &QSplitter::splitterMoved, this, [this] { m_tracksPaneDragged = true; });
    auto *sectionSettings = new QWidget(this);
    sectionSettings->setObjectName(QStringLiteral("sectionSettings"));
    auto *sectionLayout = new QVBoxLayout(sectionSettings);
    sectionLayout->setContentsMargins(0, 0, 0, 0);
    buildSectionControls(sectionLayout);
    root->addWidget(sectionSettings);
    sectionSettings->setVisible(actSectionSettings->isChecked());
    connect(actSectionSettings, &QAction::toggled, sectionSettings, &QWidget::setVisible);
    // The panel's foot: what left the toolbar.
    auto *footer = new QWidget;
    auto *footerRow = new QHBoxLayout(footer);
    footerRow->setContentsMargins(0, 0, 0, 0);
    footerRow->addWidget(m_scalarButton);
    auto *seriesButton = new QToolButton(footer);
    seriesButton->setObjectName(QStringLiteral("seriesAndSamples"));
    seriesButton->setDefaultAction(actSectionSettings);
    seriesButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    seriesButton->setAutoRaise(true);
    footerRow->addWidget(seriesButton);
    footerRow->addStretch(1);
    m_displayPanel->addFooterWidget(footer);
    auto *allProperties = new QPushButton(tr("All properties…"));
    allProperties->setObjectName(QStringLiteral("allProperties"));
    allProperties->setToolTip(tr("The full list of display settings, for anything not shown here"));
    m_displayPanel->addFooterWidget(allProperties);
    connect(allProperties, &QPushButton::clicked, this, &MeshProfilePlotDialog::openDisplayOptions);
    connect(actExportImage, &QAction::triggered, this, &MeshProfilePlotDialog::exportSectionImage);
    connect(actExportCsv, &QAction::triggered, this, &MeshProfilePlotDialog::exportSectionTable);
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
            m_gwPopup = new GroundwaterDisplayPopup(m_gwStyle, /*alongPipes=*/false, this);
        return m_gwPopup.data();
    };
    connect(m_displayPanel, &ProfileDisplayPanel::moreRequested, this,
            [popup](const QString &id, QWidget *anchor) {
                if (id == QLatin1String("shade"))
                    popup()->popUpBelow(anchor);
            });
    connect(m_displayPanel, &ProfileDisplayPanel::removeRequested, this, [this](const QString &id) {
        if (id.startsWith(QLatin1String("series:")))
            removeSeries(id.mid(7));
    });
    // A click on the plot or a track opens its row, while the panel is shown (opening a hidden
    // panel on every marker click would get in the way).
    connect(m_plot, &MeshProfilePlotWidget::elementClicked, this, [this](const QString &id) {
        if (m_displayPanel->isVisible())
            m_displayPanel->selectElement(id);
    });
    connect(m_tracks, &MeshProfileTracksWidget::trackClicked, this, [this](const QString &id) {
        if (m_displayPanel->isVisible())
            m_displayPanel->selectElement(QStringLiteral("series:") + id);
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
    connect(m_gwStyle, &GroundwaterSectionStyle::changed, this, [this] {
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
    connect(actMapMarker, &QAction::toggled, this, [this](bool on) {
        if (!on)
            m_dragAction->setChecked(false); // nothing to drag
        m_dragAction->setEnabled(on);
        if (m_overlay)
            m_overlay->setMarkerVisible(on);
        repaintMapOverlay(QStringLiteral("mesh-profile-marker-shown"));
    });
    connect(m_dragAction, &QAction::toggled, this, [this](bool on) { setMarkerToolActive(on); });

    // The Display panel's rows: a second view on the options, the groundwater style, the series
    // and the marker button.
    m_displayRows = new ProfileElementModel(this);
    m_displayRows->watch(m_options, &MeshProfilePlotOptions::changed);
    m_displayRows->watch(m_gwStyle, &GroundwaterSectionStyle::changed);
    m_displayRows->watch(m_markerAction, &QAction::toggled);
    m_displayRows->watch(this, &MeshProfilePlotDialog::definitionChanged);
    m_displayPanel->setModel(m_displayRows);
    QVector<ProfileDisplayPanel::Look> looks;
    for (const QString &name : ProfileDisplayRows::meshSectionLooks())
        looks.append({name, ProfileDisplayRows::meshSectionLook(name)});
    m_displayPanel->setLooks(QStringLiteral("section"), looks,
                             ProfileDisplayRows::meshSectionDefaults());
    refreshDisplayRows();
}

void MeshProfilePlotDialog::refreshDisplayRows()
{
    if (!m_displayRows)
        return;
    QStringList key{m_hasGroundwater ? QStringLiteral("groundwater") : QString()};
    for (const auto &s : std::as_const(m_definition.series))
        key << s.id + QChar(0x1f) + QString::number(int(s.role)) + QChar(0x1f) +
                   (s.label.isEmpty() ? s.variableKey : s.label);
    if (key == m_displayRowsKey)
        return; // the same rows; their values refresh through the watched signals
    m_displayRowsKey = key;
    ProfileDisplayRows::MeshSectionAccess access;
    access.options = m_options;
    access.groundwater = m_hasGroundwater ? m_gwStyle : nullptr;
    access.series = [this] { return m_definition.series; };
    access.setSeries = [this](const QVector<ProfileSection::SeriesDefinition> &series) {
        m_definition.series = series;
        if (m_seriesEditor)
            m_seriesEditor->setDefinition(m_definition);
        refreshSectionSeries();
        emit definitionChanged();
    };
    access.markerShown = [this] { return m_markerAction && m_markerAction->isChecked(); };
    access.setMarkerShown = [this](bool on) {
        if (m_markerAction)
            m_markerAction->setChecked(on);
    };
    m_displayRows->setElements(ProfileDisplayRows::meshSection(access));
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

void MeshProfilePlotDialog::setupSavedProfile()
{
    using openswmmvis::project::SavedProfileBinding;
    auto *store = m_projectWindow ? ProfileSectionStore::forOwner(m_projectWindow) : nullptr;
    m_binding = new SavedProfileBinding(
        store,
        [this] {
            auto captured = definition();
            captured.view = viewState();
            return captured;
        },
        [this](const ProfileSection::Definition &saved, QString *error) {
            if (!setDefinition(saved, error))
                return false;
            if (saved.view)
                applyViewState(*saved.view);
            return true;
        },
        this);
    // Every edit a saved profile keeps reaches its entry.
    const auto edited = [this] { m_binding->captureChanged(); };
    connect(this, &MeshProfilePlotDialog::definitionChanged, m_binding, edited);
    connect(m_markerAction, &QAction::toggled, m_binding, edited);
    connect(m_plot, &MeshProfilePlotWidget::cursorChainageChanged, m_binding, edited);
    connect(m_plot, &MeshProfilePlotWidget::viewRangeChanged, m_binding, edited);
    if (m_markerTool)
        connect(m_markerTool, &MapToolProfileMarker::markerChainageChanged, m_binding, edited);
    connect(m_gwStyle, &GroundwaterSectionStyle::changed, this, [this] {
        // The user's choice becomes the next profile's default; a saved view shown is not one.
        if (!m_applyingView)
            GroundwaterSectionStyle::shared()->fromJson(m_gwStyle->toJson());
        m_binding->captureChanged();
    });
    connect(m_binding, &SavedProfileBinding::bindingChanged, this,
            &MeshProfilePlotDialog::refreshSavedControls);
    connect(m_binding, &SavedProfileBinding::renamed, this, &MeshProfilePlotDialog::showTitle);
    connect(m_binding, &SavedProfileBinding::saveFailed, this,
            [this](const QString &error) { m_sectionStatus->setText(error); });
    connect(m_saveAction, &QAction::triggered, this, [this] { promptSave(false); });
    connect(m_saveAsNewAction, &QAction::triggered, this, [this] { promptSave(true); });
    connect(m_revertAction, &QAction::triggered, this, [this] {
        QString error;
        if (!m_binding->revert(&error))
            m_sectionStatus->setText(error);
    });
    connect(m_savedListButton, &QToolButton::clicked, this,
            &MeshProfilePlotDialog::savedProfilesRequested);
    if (store)
        connect(store, &ProfileSectionStore::definitionsChanged, this,
                &MeshProfilePlotDialog::refreshSavedControls);
    refreshSavedControls();
}

void MeshProfilePlotDialog::refreshSavedControls()
{
    const bool saved = m_binding->isSaved();
    m_saveAction->setEnabled(m_binding->hasStore());
    m_revertAction->setEnabled(m_binding->canRevert());
    m_saveAction->setToolTip(
        saved ? tr("Saved as %1. It updates as you change it; Save sets the point Revert returns "
                   "to.")
                    .arg(m_binding->savedName())
              : tr("Save this section in the project"));
    if (saved && windowTitle() != m_binding->savedName())
        showTitle(m_binding->savedName());
    QList<openswmmvis::project::ModelProfile> modelProfiles;
    if (m_projectWindow && m_projectWindow->modelLayer() &&
        m_projectWindow->modelLayer()->engine())
        modelProfiles = openswmmvis::project::readProfiles(m_projectWindow->modelLayer()->engine());
    auto *store = m_projectWindow ? ProfileSectionStore::forOwner(m_projectWindow, false) : nullptr;
    const auto entries = openswmmvis::project::savedProfileEntries(
        store ? store->definitions() : QVector<ProfileSection::Definition>{}, modelProfiles);
    m_savedListButton->setText(tr("Saved profiles (%1)").arg(entries.size()));
}

void MeshProfilePlotDialog::promptSave(bool asNew)
{
    if (m_binding->isSaved() && !asNew) {
        QString error;
        if (!m_binding->save(&error))
            m_sectionStatus->setText(error);
        return;
    }
    const QString suggested =
        m_binding->isSaved() ? tr("%1 (copy)").arg(m_binding->savedName()) : m_definition.title;
    bool accepted = false;
    const QString name =
        QInputDialog::getText(this, asNew ? tr("Save as new profile") : tr("Save profile"),
                              tr("Name:"), QLineEdit::Normal, suggested, &accepted);
    if (!accepted)
        return;
    QString error;
    if (!saveProfileAs(name, &error))
        QMessageBox::warning(this, tr("Save profile"), error);
}

bool MeshProfilePlotDialog::saveProfileAs(const QString &name, QString *error)
{
    return m_binding->saveAs(name, error);
}

bool MeshProfilePlotDialog::openSaved(const QString &id, QString *error)
{
    return m_binding->open(id, error);
}

ProfileSection::ViewState MeshProfilePlotDialog::viewState() const
{
    ProfileSection::ViewState view;
    view.markerShown = !m_markerAction || m_markerAction->isChecked();
    if (m_plot->hasCursor() && std::isfinite(m_plot->cursorChainage()) &&
        m_plot->cursorChainage() >= 0.0)
        view.markerStation = m_plot->cursorChainage();
    view.zoom = ProfileSection::zoomOf(*m_plot);
    view.groundwater = m_gwStyle->toJson();
    return view;
}

void MeshProfilePlotDialog::applyViewState(const ProfileSection::ViewState &view)
{
    m_applyingView = true;
    m_markerAction->setChecked(view.markerShown);
    if (std::isfinite(view.markerStation)) {
        m_plot->setCursorChainage(view.markerStation);
        emit m_plot->cursorChainageChanged(m_plot->cursorChainage());
    }
    ProfileSection::applyZoom(*m_plot, view.zoom);
    if (!view.groundwater.isEmpty())
        m_gwStyle->fromJson(view.groundwater);
    m_applyingView = false;
}

void MeshProfilePlotDialog::showTitle(const QString &title)
{
    m_definition.title = title;
    if (auto *field = findChild<QLineEdit *>(QStringLiteral("sectionTitle")))
        field->setText(title);
    setWindowTitle(title.isEmpty() ? tr("2D Mesh Profile") : title);
}

void MeshProfilePlotDialog::refreshGroundwater()
{
    m_gwStations.clear();
    IMesh2DSource *source = m_results ? m_results->source() : nullptr;
    m_gwGeneration = source ? source->resultGeneration() : -1;
    openswmmvis::results::SigmaColumnModel model(source);
    const bool has = source && model.hasGroundwater();
    if (has != m_hasGroundwater) {
        m_hasGroundwater = has; // the panel offers groundwater rows only with groundwater
        refreshDisplayRows();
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
    if (!m_gwStyle->showTable() || !row || !row->isVisible())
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
    GroundwaterSectionStyle *style = m_gwStyle;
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
