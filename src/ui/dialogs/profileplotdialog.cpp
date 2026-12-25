/**
 * @file      profileplotdialog.cpp
 * @brief     Composition: a `ProfilePlotWidget` (the chart) in the center, a `ProfileLayerPanel`
 *            on the right (layer toggles), a Sources panel listing every `SWMMResultsLayer` in the
 *            active project's `AnimationController`.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/dialogs/profileplotdialog.h"

#include "project/modelannotations.h"
#include "project/savedprofiles.h"
#include "project/savedprofilebinding.h"
#include "project/profilesectionstore.h"
#include "plot/profilezoom.h"
#include "ui/util/usernotice.h"
#include "ui/theme/iconfactory.h"
#include "ui/dialogs/dialoglayoutpersistence.h"

#include "animation/animationcontroller.h"
#include "layers/gisrasterlayer.h"
#include "layers/openswmmvislayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmm2dresultslayer.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"
#include "map/mapcanvas.h"
#include "map/meshprofileoverlay.h"
#include "plot/groundwatersectionstyle.h"
#include "results/sigmacolumnmodel.h"
#include "render/sublayers/groundwatertablesublayer.h"
#include "ui/widgets/groundwaterdisplaypopup.h"
#include "map/tools/maptoolprofilemarker.h"
#include "scene/globeview.h"
#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"
#include "plot/profileattributesampler.h"
#include "plot/meshprofilesampler.h"
#include "plot/profileattributetrackoptions.h"
#include "plot/profileattributetrackswidget.h"
#include "plot/profiledisplayrows.h"
#include "plot/profileelementmodel.h"
#include "ui/widgets/profiledisplaypanel.h"
#include "plot/profilenetworkadapter.h"
#include "plot/profileplotoptions.h"
#include "plot/profilesourcefetcher.h"
#include "swmmvisprojectwindow.h"
#include "core/unitsystem.h"

#include <QCursor>
#include <QLocale>
#include "plot/plotattribute.h"
#include "ui/dialogs/profileoptionsdialog.h"
#include "ui/dialogs/profileresultsources.h"
#include "ui/widgets/attributepickermenu.h"
#include "ui/widgets/profilelayerpanel.h"
#include "selection/selectionmanager.h"

#include <ogr_spatialref.h>
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>

#include <algorithm>
#include <cmath>
#include <limits>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QFutureWatcher>
#include <QMenu>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QSettings>
#include <QToolButton>
#include <QtConcurrent>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QStyle>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>

namespace
{
/*! QSettings group holding the attribute-tracks selection + styling. One
 *  app-wide group (not per-model): which attributes an engineer inspects is
 *  a personal working preference, like the profile's layer toggles. */
const char *const kTrackSettingsGroup = "ProfilePlot/AttributeTracks";

/*! Smallest height the attribute-tracks pane can be dragged to, and the
 *  threshold below which a shown pane counts as "not really visible" and is
 *  re-expanded. Roughly one track row plus its axis. */
constexpr int kTracksPaneMinHeightPx = 72;
} // namespace

namespace
{

// Tiny color-chip swatch for the sources-panel rows.
/**
 * @brief Render a circular source-color swatch into an owned icon value.
 * @param[in] c Fill color; outline uses darker(140).
 * @param[in] sizePx Pixmap side in pixels (normally 14); no positive-size validation.
 * @return Icon containing the transparent-background pixmap; no caller deletion.
 */
QIcon chipIcon(const QColor &c, int sizePx = 14)
{
    QPixmap p(sizePx, sizePx);
    p.fill(Qt::transparent);
    QPainter g(&p);
    g.setRenderHint(QPainter::Antialiasing, true);
    g.setBrush(c);
    g.setPen(QPen(c.darker(140), 1));
    g.drawEllipse(1, 1, sizePx - 2, sizePx - 2);
    return QIcon(p);
}

} // namespace

ProfilePlotDialog::ProfilePlotDialog(SWMMModelLayer *model, AnimationController *anim,
                                     const ProfileRouter::Path &path,
                                     SWMMVisProjectWindow *projectWindow, QWidget *parent)
    : openswmmvis::ui::PlotPanelView(parent), m_model(model),
      m_canvas(projectWindow ? projectWindow->canvas() : nullptr), m_projectWindow(projectWindow),
      m_anim(anim), m_routerPath(path)
{
    setWindowTitle(tr("Profile Plot"));
    // Iteration 2 (D2) — naming wires the app-wide layout persistence.
    setObjectName(QStringLiteral("ProfilePlotDialog"));
    // Single options object — shared by the layer panel (visibility
    // checkboxes), the plot widget (theming + legend), and the property-
    // model-driven Display Options dialog.  Any setter on it propagates
    // through the `changed()` signal.
    m_options = new ProfilePlotOptions(this);
    // Attribute-tracks options — restored from settings before buildLayout()
    // so the menu checks and pane visibility come up as the user left them.
    // (readFrom emits changed() but nothing is connected yet — harmless.)
    m_trackOptions = new ProfileAttributeTrackOptions(this);
    {
        QSettings s;
        s.beginGroup(QLatin1String(kTrackSettingsGroup));
        m_trackOptions->readFrom(s);
        s.endGroup();
    }
    resize(960, 560);

    // Materialize static path geometry from the model.  Terrain sampling
    // is opt-in (driven by the layer panel's "Use terrain" toggle); see
    // `rebuildTerrainSamples()`, which queries the project window
    // dynamically so the ground line follows whichever terrain raster is
    // active right now — not whichever one was active at construction.
    m_pathStatic = ProfileNetworkAdapter::buildPathStaticFromModel(model, path);

    // This tab's groundwater display starts as the shared default (see groundwaterStyle()).
    m_gwStyle = new GroundwaterSectionStyle(this);
    m_gwStyle->fromJson(GroundwaterSectionStyle::shared()->toJson());
    buildLayout();
    populateSourcesPanel();
    rebindSources();
    setupSavedProfile();

    refreshLidWaterStates();

    // Initial cursor from the controller.
    if (m_anim) {
        connect(m_anim, &AnimationController::primaryLayerChanged, this,
                &ProfilePlotDialog::refreshLidWaterStates);
        connect(m_anim, &AnimationController::currentTimeChanged, this,
                &ProfilePlotDialog::onAnimationTimeChanged);
        // Push the current time so the lines render on dialog open.
        if (auto *primary = m_anim->primaryLayer())
            onAnimationTimeChanged(primary->currentDateTime());
    }
    if (m_canvas) {
        /**
         * @brief Refresh source discovery after a 1D results-layer change. Argument `layer`:
         * nullable borrowed changed canvas layer, used only for dynamic type check. Returns: no
         * value; other layer types are ignored.
         */
        auto refreshForResultLayerChange = [this](OpenSWMMVisLayer *layer) {
            if (!qobject_cast<SWMMResultsLayer *>(layer))
                return;
            populateSourcesPanel();
            rebindSources();
        };
        connect(m_canvas, &MapCanvas::layerAdded, this, refreshForResultLayerChange);
        connect(m_canvas, &MapCanvas::layerRemoved, this, refreshForResultLayerChange);
    }

    // The dock owns the view; the project owns its data. Disconnect before
    // project teardown, including secondary projects used as result sources.
    subscribeProjectClose(m_projectWindow);
}

SWMMVisProjectWindow *ProfilePlotDialog::projectWindow() const
{
    return m_projectWindow.data();
}

void ProfilePlotDialog::plotActivationChanged(bool active)
{
    // The marker leaves the map with the plot and comes back with it; its button keeps its state.
    bindMapMarker(active && m_actMapMarker && m_actMapMarker->isChecked());
    if (active && m_anim)
        onAnimationTimeChanged(m_anim->currentDateTime());
}

ProfilePlotDialog::~ProfilePlotDialog()
{
    // Defensive teardown — when this dialog dies during a multi-window
    // close cascade (e.g. main window closeEvent walks topLevelWidgets
    // and closes every ProfilePlotDialog while the closing project
    // window is still emitting signals in the same event-loop tick),
    // Qt's automatic disconnect-on-destruction has a small window where
    // a signal already in the queue can still be delivered to a moved-
    // from receiver.  Disconnect every external sender up-front so any
    // late delivery is a no-op against this object.
    setMapMarkerShown(false); // unbind the overlay and give the map its tool back
    if (m_anim)
        disconnect(m_anim.data(), nullptr, this, nullptr);
    if (m_model)
        disconnect(m_model.data(), nullptr, this, nullptr);
    if (m_canvas)
        disconnect(m_canvas.data(), nullptr, this, nullptr);
    if (m_projectWindow)
        disconnect(m_projectWindow.data(), nullptr, this, nullptr);
    for (auto *pw : std::as_const(m_observedProjects)) {
        if (pw && pw != m_projectWindow.data())
            disconnect(pw, nullptr, this, nullptr);
    }
    m_observedProjects.clear();
    // Drop layer references in the menu hash and pre-emptively cut every
    // signal from the layer side so a late `destroyed()` delivery cannot
    // fire our removeAction lambda against a half-destroyed dialog.
    for (auto it = m_actionLayer.begin(); it != m_actionLayer.end(); ++it) {
        if (auto *layer = it.value().data())
            disconnect(layer, nullptr, this, nullptr);
    }
    m_actionLayer.clear();
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------

void ProfilePlotDialog::buildLayout()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    // ── Toolbar ──────────────────────────────────────────────────────────
    // Re-use the main app's SVG icons (defined in resources/swmmvis.qrc) so
    // the dialog matches the look of the map toolbar.
    auto *toolbar = new QToolBar(this);
    toolbar->setObjectName(QStringLiteral("profileToolbar"));
    toolbar->setIconSize(QSize(20, 20));
    // Explicit Select (Identify) toggle: the default plot mode, but
    // implicit "no button checked = identify" was confusing for users.
    // Listed first so it reads as the home / resting state.
    auto *actSelect = toolbar->addAction(
        openswmmvis::ui::IconFactory::icon(QStringLiteral("Select")), tr("Select"));
    auto *actZoomIn = toolbar->addAction(
        openswmmvis::ui::IconFactory::icon(QStringLiteral("ZoomIn")), tr("Zoom In"));
    auto *actZoomOut = toolbar->addAction(
        openswmmvis::ui::IconFactory::icon(QStringLiteral("ZoomOut")), tr("Zoom Out"));
    auto *actFit = toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Extent")),
                                      tr("Fit to Path"));
    auto *actPan =
        toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Move")), tr("Pan"));
    actSelect->setCheckable(true);
    actSelect->setChecked(true); // default mode
    actSelect->setToolTip(tr("Select  —  click an element to identify / select"));
    actZoomIn->setCheckable(true);
    actZoomOut->setCheckable(true);
    actPan->setCheckable(true);
    actZoomIn->setToolTip(tr("Zoom In  —  click or drag a rectangle"));
    actZoomOut->setToolTip(tr("Zoom Out  —  click or drag a rectangle"));
    actFit->setShortcut(QKeySequence(Qt::Key_Home));
    actFit->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    // Mutually-exclusive mode group — Qt handles the un-checking so our
    // toggled() handlers don't cross-call each other and recurse into a
    // stack overflow when the user switches modes.
    auto *modeGroup = new QActionGroup(this);
    modeGroup->setExclusive(true);
    modeGroup->addAction(actSelect);
    modeGroup->addAction(actZoomIn);
    modeGroup->addAction(actZoomOut);
    modeGroup->addAction(actPan);
    toolbar->addSeparator();
    // Sources drop-down — replaces the old right-side sources panel.
    // Each result layer in the project's AnimationController gets a
    // checkable QAction; the button's text shows a (selected/total)
    // summary, updated whenever the popup is dismissed. The button is not shown: the runs are
    // the Display panel's "Compared runs" rows (P4); its menu keeps the per-run actions.
    m_sourceButton = new QToolButton(this);
    m_sourceButton->hide();
    m_sourceButton->setText(tr("Sources"));
    m_sourceButton->setIcon(openswmmvis::ui::IconFactory::icon(QStringLiteral("ResultSources")));
    m_sourceButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_sourceButton->setPopupMode(QToolButton::InstantPopup);
    m_sourceMenu = new QMenu(m_sourceButton);
    m_sourceButton->setMenu(m_sourceMenu);

    // Hydraulic overlays share one group and the same options as the
    // Display Options editor. HGL restores the user's line/fill combination.
    // Not on the toolbar (P4: the Display panel's rows switch the same options); the named
    // actions stay so each switch's state is saved with the dialog's layout.
    auto *actHgl = new QAction(
        openswmmvis::ui::IconFactory::icon(QStringLiteral("ProfileHgl")), tr("HGL"), this);
    actHgl->setObjectName(QStringLiteral("showCurrentHgl"));
    actHgl->setCheckable(true);
    actHgl->setChecked(m_options->currentHglLine() || m_options->currentHglFill());
    actHgl->setToolTip(tr(
        "Show hydraulic grade line (HGL) and its water fill. Line and fill styles can be set separately in Display Options."));
    connect(actHgl, &QAction::toggled, this, [this, line = true, fill = true](bool on) mutable {
        if (!on) {
            line = m_options->currentHglLine();
            fill = m_options->currentHglFill();
        }
        {
            QSignalBlocker block(m_options);
            m_options->setCurrentHglLine(on && line);
            m_options->setCurrentHglFill(on && fill);
        }
        emit m_options->changed();
    });
    auto *actEgl = new QAction(
        openswmmvis::ui::IconFactory::icon(QStringLiteral("ProfileEgl")), tr("EGL"), this);
    actEgl->setObjectName(QStringLiteral("showCurrentEgl"));
    actEgl->setCheckable(true);
    actEgl->setChecked(m_options->currentEgl());
    actEgl->setToolTip(tr("Show energy grade line (EGL), including velocity head."));
    connect(actEgl, &QAction::toggled, m_options, &ProfilePlotOptions::setCurrentEgl);
    auto *actFlooding = new QAction(
        openswmmvis::ui::IconFactory::icon(QStringLiteral("ProfileFlooding")), tr("Surcharge"),
        this);
    actFlooding->setObjectName(QStringLiteral("showFloodingGlyphs"));
    actFlooding->setCheckable(true);
    actFlooding->setChecked(m_options->showFloodingGlyphs());
    actFlooding->setToolTip(tr(
        "Show surface surcharge / flooding glyphs when node head reaches the surcharge threshold. Independent of HGL visibility."));
    connect(actFlooding, &QAction::toggled, m_options, &ProfilePlotOptions::setShowFloodingGlyphs);
    connect(m_options, &ProfilePlotOptions::changed, this, [this, actHgl, actEgl, actFlooding] {
        const QSignalBlocker hglBlock(actHgl), eglBlock(actEgl), floodBlock(actFlooding);
        actHgl->setChecked(m_options->currentHglLine() || m_options->currentHglFill());
        actEgl->setChecked(m_options->currentEgl());
        actFlooding->setChecked(m_options->showFloodingGlyphs());
    });

    const bool haveLid = std::any_of(m_pathStatic.nodes.cbegin(), m_pathStatic.nodes.cend(),
                                     [](const auto &node) { return !node.lidLayers.isEmpty(); });
    m_haveLid = haveLid; // the Display panel offers the LID rows
    m_actLidWater =
        new QAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("ProfileLidWater")),
                    tr("LID water states"), this);
    m_actLidWater->setObjectName(QStringLiteral("showLidWaterStates"));
    m_actLidWater->setCheckable(true);
    m_actLidWater->setChecked(true);
    m_actLidWater->setToolTip(tr(
        "Blue intensity shows pore saturation. Solid cyan marks a resolved water table; dashed cyan marks the base of a perched saturated zone. Uses the primary results source."));
    m_actLidHead =
        new QAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("ProfileLidHead")),
                    tr("Outlet-layer head"), this);
    m_actLidHead->setObjectName(QStringLiteral("showLidOutletHead"));
    m_actLidHead->setCheckable(true);
    m_actLidHead->setToolTip(tr(
        "Show Richards total head in the porous cell at the lowest outgoing connection on this profile (or the lowest outgoing connection if none is on the profile). Hover over the LID for the connection and layer."));
    connect(m_actLidWater, &QAction::toggled, this, &ProfilePlotDialog::refreshLidWaterStates);
    connect(m_actLidHead, &QAction::toggled, this, &ProfilePlotDialog::refreshLidWaterStates);

    // Quick toggle for the 2D inundation overlay; mirrors the
    // show2DInundation option (also in Display Options).
    m_actShow2D = new QAction(
        openswmmvis::ui::IconFactory::icon(QStringLiteral("Inundation2D")), tr("2D Inundation"),
        this);
    m_actShow2D->setObjectName(QStringLiteral("show2DInundation"));
    m_actShow2D->setToolTip(tr("Overlay the active 2D results layer's water "
                               "surface (mesh bed + interpolated depth) along "
                               "the profile, animated with the cursor."));
    m_actShow2D->setCheckable(true);
    m_actShow2D->setChecked(m_options->show2DInundation());
    connect(m_actShow2D, &QAction::toggled, this, [this](bool on) {
        m_options->setShow2DInundation(on); // options.changed → rebuild
    });
    // Its maximum over the run, the 2D counterpart of the Max HGL; mirrors
    // the showMax2DInundation option (also in Display Options).
    m_actShowMax2D =
        new QAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("Inundation2DMax")),
                    tr("Max 2D Inundation"), this);
    m_actShowMax2D->setObjectName(QStringLiteral("showMax2DInundation"));
    m_actShowMax2D->setToolTip(tr("Overlay the maximum over the run of the active 2D results "
                                  "layer's water surface along the profile, beneath the "
                                  "current 2D band."));
    m_actShowMax2D->setCheckable(true);
    m_actShowMax2D->setChecked(m_options->showMax2DInundation());
    connect(m_actShowMax2D, &QAction::toggled, m_options,
            &ProfilePlotOptions::setShowMax2DInundation);
    // The station cursor and its marker on the map and in the 3D view, draggable in either.
    m_actMapMarker =
        toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("ProfileMarker")),
                           tr("Marker on map and 3D"));
    m_actMapMarker->setObjectName(QStringLiteral("showMapMarker"));
    m_actMapMarker->setProperty("noLayoutPersistence", true); // it takes the map tool
    m_actMapMarker->setCheckable(true);
    m_actMapMarker->setToolTip(tr("Show a marker on the map and in the 3D view that follows the "
                                  "profile's station cursor; drag either to move the other."));
    connect(m_actMapMarker, &QAction::toggled, this, &ProfilePlotDialog::setMapMarkerShown);
    if (auto *button = qobject_cast<QToolButton *>(toolbar->widgetForAction(m_actMapMarker)))
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toolbar->addSeparator();
    // Save keeps the profile in the project (and its links in the model's [PROFILES]); once saved
    // it follows its edits, and Revert returns to the last Save.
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
    root->addWidget(toolbar);

    // Header banner with the path summary.
    QString header = tr("Path: %1 nodes, %2 links")
                         .arg(m_pathStatic.nodes.size())
                         .arg(m_pathStatic.links.size());
    if (!m_pathStatic.nodes.isEmpty() && !m_pathStatic.chainage.isEmpty()) {
        header += tr("  ·  Length: %1").arg(m_pathStatic.chainage.last(), 0, 'f', 1);
    }
    auto *headerLabel = new QLabel(header, this);
    root->addWidget(headerLabel);

    // Center row: plot + right column.
    auto *centre = new QHBoxLayout;
    centre->setSpacing(6);
    root->addLayout(centre, /*stretch=*/1);
    // The Display panel (P4): one row per thing drawn, right of the figure, hidden at first.
    m_displayPanel = new ProfileDisplayPanel(this);

    m_plot = new ProfilePlotWidget(this);
    m_plot->setGroundwaterStyle(m_gwStyle);
    {
        // One popup, from the shading row's "Color map and range…" or a click on the color bar.
        const auto popup = [this] {
            if (!m_gwPopup)
                m_gwPopup = new GroundwaterDisplayPopup(m_gwStyle, /*alongPipes=*/true, this);
            return m_gwPopup.data();
        };
        connect(m_displayPanel, &ProfileDisplayPanel::moreRequested, this,
                [popup](const QString &id, QWidget *anchor) {
                    if (id == QLatin1String("shade"))
                        popup()->popUpBelow(anchor);
                });
        connect(m_plot, &ProfilePlotWidget::groundwaterSettingsRequested, this,
                [popup] { popup()->popUpAt(QCursor::pos()); });
        connect(m_gwStyle, &GroundwaterSectionStyle::changed, this,
                [this] {
                    if (m_markerOverlay)
                        placeMapMarker(m_plot->stationCursor());
                });
    }
    // Station cursor -> the marker on the map and in the 3D view (display-only there: no echo).
    connect(m_plot, &ProfilePlotWidget::stationCursorChanged, this,
            &ProfilePlotDialog::placeMapMarker);
    m_plot->setPath(m_pathStatic);
    m_plot->setOptions(m_options);

    // Attribute-tracks pane: the profile and the tracks share a vertical
    // splitter. The splitter's objectName is load-bearing — the app-wide
    // DialogLayoutWatcher persists named splitter state (incl. the
    // collapsed position) under Dialogs/ProfilePlotDialog/splitter/….
    m_profileSplit = new QSplitter(Qt::Vertical, this);
    m_profileSplit->setObjectName(QStringLiteral("profileSplit"));
    m_profileSplit->setChildrenCollapsible(false);
    // The plot goes in through a holder whose right margin absorbs the tracks
    // scroll area's vertical scrollbar. Both panes map x as
    // `left + frac * (width - leftGutter - rightGutter)`, so column alignment
    // holds only while their widths agree — and `setWidgetResizable(true)`
    // shrinks the tracks widget to the VIEWPORT, i.e. by the scrollbar width
    // the moment the pane has to scroll (which is exactly what the scroll area
    // is here for). Without this the last node sits a full scrollbar-width
    // off between the panes. Zero on styles with transient/overlay scrollbars.
    m_plotHolder = new QWidget(m_profileSplit);
    auto *plotHolderLayout = new QHBoxLayout(m_plotHolder);
    plotHolderLayout->setContentsMargins(0, 0, 0, 0);
    plotHolderLayout->setSpacing(0);
    plotHolderLayout->addWidget(m_plot);
    m_profileSplit->addWidget(m_plotHolder);
    m_tracks = new ProfileAttributeTracksWidget;
    m_tracks->setOptions(m_trackOptions);
    // Review A-01 — the profile's node cursor also reads the visible tracks' values.
    m_plot->setNodeDetailsProvider([tracks = QPointer<ProfileAttributeTracksWidget>(m_tracks)](
                                       int pathNodeIdx) {
        return tracks && tracks->isVisible() ? tracks->valuesTextAtNode(pathNodeIdx) : QString();
    });
    // Scroll container: each track demands a fixed minimum height, and all
    // 11 attributes at once would otherwise force the DIALOG taller than
    // the screen. Inside a scroll area the pane scrolls instead.
    m_tracksScroll = new QScrollArea(m_profileSplit);
    m_tracksScroll->setWidgetResizable(true);
    m_tracksScroll->setFrameShape(QFrame::NoFrame);
    m_tracksScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_tracksScroll->setWidget(m_tracks);
    m_profileSplit->addWidget(m_tracksScroll);
    // The scrollbar comes and goes as tracks are added / the pane is dragged;
    // the tracks widget resizes exactly when it does, so watch that.
    m_tracks->installEventFilter(this);
    // Neither pane collapses by dragging. The tracks pane used to be
    // collapsible, with the master toggle unchecked once it hit zero — but
    // a mere click on the handle grip could snap the pane to zero and hide
    // it, and a persisted zero-height split made "Show tracks" appear to do
    // nothing. The toggle is now the only hide affordance; the drag floor is
    // the pane's minimum height.
    m_profileSplit->setCollapsible(0, false);
    m_profileSplit->setCollapsible(1, false);
    m_tracksScroll->setMinimumHeight(kTracksPaneMinHeightPx);
    m_profileSplit->setStretchFactor(0, 3);
    m_profileSplit->setStretchFactor(1, 1);
    m_displaySplit = new QSplitter(Qt::Horizontal, this);
    m_displaySplit->setObjectName(QStringLiteral("displaySplitter"));
    m_displaySplit->addWidget(m_profileSplit);
    m_displaySplit->addWidget(m_displayPanel);
    m_displaySplit->setCollapsible(0, false);
    m_displaySplit->setCollapsible(1, false);
    m_displaySplit->setStretchFactor(0, 1);
    m_displaySplit->setStretchFactor(1, 0);
    centre->addWidget(m_displaySplit, /*stretch=*/1);

    buildAttributeTracksUi();
    toolbar->addSeparator();
    // The Display panel styles what the plot draws, one row per element; "All properties…" at
    // its foot keeps the full options tree (P4).
    m_displayAction =
        toolbar->addAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("ChartProperties")),
                           tr("Display"));
    m_displayAction->setObjectName(QStringLiteral("showDisplayPanel"));
    m_displayAction->setCheckable(true);
    m_displayAction->setToolTip(tr("Show or hide the Display panel: what is drawn, and how"));
    if (auto *button = qobject_cast<QToolButton *>(toolbar->widgetForAction(m_displayAction)))
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_displayPanel->setVisible(m_displayAction->isChecked());
    connect(m_displayAction, &QAction::toggled, m_displayPanel, &QWidget::setVisible);
    auto *actExport = toolbar->addAction(
        openswmmvis::ui::IconFactory::icon(QStringLiteral("ExportImage")), tr("Export image…"));
    actExport->setObjectName(QStringLiteral("exportProfile"));

    // Distance / elevation axis labels — pulled from the active project's
    // UnitSystem so the suffix matches the rest of the GUI.  Re-applied
    // whenever FLOW_UNITS changes so the chart never lies about its units.
    /**
     * @brief Copy project/global length labels into plot axis captions. Takes no arguments and
     * returns no value; changes display labels only, not coordinate magnitudes.
     */
    auto applyAxisLabels = [this]() {
        auto *us = m_projectWindow ? m_projectWindow->unitSystem() : UnitSystem::instance();
        const QString unit = us ? us->lengthLabel() : QString();
        const QString xLab = unit.isEmpty() ? tr("Distance") : tr("Distance (%1)").arg(unit);
        const QString yLab = unit.isEmpty() ? tr("Elevation") : tr("Elevation (%1)").arg(unit);
        m_plot->setAxisLabels(xLab, yLab);
    };
    applyAxisLabels();
    if (auto *us = m_projectWindow ? m_projectWindow->unitSystem() : UnitSystem::instance()) {
        connect(us, &UnitSystem::unitsChanged, this,
                [applyAxisLabels](swmm_FlowUnitsProperty) { applyAxisLabels(); });
    }

    // The right column used to host a "Sources" GroupBox + the per-source
    // visibility checkboxes.  Sources are now driven by a drop-down on
    // the toolbar (m_sourceButton, populated below), and every other
    // toggle lives in the Display Options dialog backed by QPropertyModel.
    // So the plot widget takes the full width.

    // Helpers: marshall LayerToggles ⇄ ProfilePlotOptions so the panel,
    // the plot widget, and the property-model-driven Display Options
    // dialog stay in sync.
    /**
     * @brief Snapshot plot toggles with resolved ground selection. Argument `o`: required borrowed
     * options object. Returns: owned layer-toggle value; useTerrainGround is true for mesh or DEM
     * and false for node rims.
     */
    auto togglesFromOptions = [this](ProfilePlotOptions *o) {
        ProfilePlotWidget::LayerToggles t;
        t.currentHglLine = o->currentHglLine();
        t.currentHglFill = o->currentHglFill();
        t.currentEgl = o->currentEgl();
        t.maxHglBand = o->maxHglBand();
        t.maxHglLine = o->maxHglLine();
        t.maxEglLine = o->maxEglLine();
        t.showNodeLabels = o->showNodeLabels();
        t.showLinkLabels = o->showLinkLabels();
        t.inlineNodeLabels = o->inlineNodeLabels();
        t.labelOrientation =
            static_cast<ProfilePlotWidget::LayerToggles::LabelOrientation>(o->labelOrientation());
        t.labelAngleDeg = o->labelAngleDeg();
        // The widget draws `terrainSamples` as the ground whenever this is
        // set — DEM or 2D mesh alike; only NodeRims falls back to rims.
        t.useTerrainGround = (resolvedGroundSource() != ProfilePlotOptions::NodeRims);
        return t;
    };
    /**
     * @brief Copy widget toggles into a borrowed options object. Argument `o`: required mutable
     * options. Argument `t`: borrowed toggle value. Returns: no value; setters may notify live
     * listeners, terrain flag maps to TerrainDEM or Auto. This retained helper is currently unused.
     */
    auto applyTogglesToOptions = [](ProfilePlotOptions *o,
                                    const ProfilePlotWidget::LayerToggles &t) {
        o->setCurrentHglLine(t.currentHglLine);
        o->setCurrentHglFill(t.currentHglFill);
        o->setCurrentEgl(t.currentEgl);
        o->setMaxHglBand(t.maxHglBand);
        o->setMaxHglLine(t.maxHglLine);
        o->setMaxEglLine(t.maxEglLine);
        o->setShowNodeLabels(t.showNodeLabels);
        o->setShowLinkLabels(t.showLinkLabels);
        o->setInlineNodeLabels(t.inlineNodeLabels);
        o->setLabelOrientation(
            static_cast<ProfilePlotOptions::LabelOrientation>(t.labelOrientation));
        o->setLabelAngleDeg(t.labelAngleDeg);
        o->setGroundSource(t.useTerrainGround ? ProfilePlotOptions::TerrainDEM
                                              : ProfilePlotOptions::Auto);
    };

    Q_UNUSED(applyTogglesToOptions); // panel-side sync removed; kept the
                                     // lambda for future use.

    // Initial ground line: Auto samples the 2D mesh when the project has
    // one, so the first paint already shows the mesh surface between nodes.
    rebuildTerrainSamples();
    m_plot->setPath(m_pathStatic);
    // Initial push: options → plot widget (visibility / labels / terrain).
    m_plot->setLayerToggles(togglesFromOptions(m_options));
    // Record the plot-level styles as they stand now, so the FIRST edit is
    // recognized as an edit. Seeding deliberately restyles nothing — opening
    // the dialog must not stamp defaults over each source's saved style.
    pushEditedPlotStylesToSources();

    // Options → plot.  Drives visibility, label rendering, and the
    // ground re-sample whenever the resolved ground source changes.
    // Also reruns rebindSources so per-output visibility flips propagate
    // to the series list (the widget reads visibility from series, not
    // from LayerToggles).
    connect(m_options, &ProfilePlotOptions::changed, this, [this, togglesFromOptions]() {
        const auto t = togglesFromOptions(m_options);
        // Re-sample when the RESOLVED source moves (rims ⇄ mesh ⇄ DEM) —
        // mesh and DEM both set useTerrainGround, so compare the source.
        const bool terrainChanged = (resolvedGroundSource() != m_lastGroundSource);
        m_plot->setLayerToggles(t);
        if (terrainChanged) {
            rebuildTerrainSamples();
            m_plot->setPath(m_pathStatic);
            // setPath rebuilt the virtual-chainage table — re-share it.
            syncTracksAxes();
        }
        // 2D inundation overlay follows its option (Display Options tree or
        // the toolbar toggle — both write the same property). The stations
        // serve the current and the max surface, so either keeps them bound.
        const bool show2D = m_options->show2DInundation();
        if (m_actShow2D && m_actShow2D->isChecked() != show2D) {
            QSignalBlocker b(m_actShow2D);
            m_actShow2D->setChecked(show2D);
        }
        const bool showMax2D = m_options->showMax2DInundation();
        if (m_actShowMax2D && m_actShowMax2D->isChecked() != showMax2D) {
            QSignalBlocker b(m_actShowMax2D);
            m_actShowMax2D->setChecked(showMax2D);
        }
        const bool want2D = show2D || showMax2D;
        if (want2D != (m_surface2DLayer != nullptr))
            rebuildSurface2DStations();
        else if (m_options->showMax2DInundation() && !m_surface2DMaxApplied)
            requestSurface2DEnvelope();
        // A plot-level line style the user just edited has to reach the
        // sources before the series are rebuilt from them — otherwise the
        // edit is invisible (see pushEditedPlotStylesToSources).
        pushEditedPlotStylesToSources();
        rebindSources();
    });

    // Toolbar actions → plot.  ZoomIn / ZoomOut / Pan are mutually-exclusive
    // mode toggles.  A second click on the active mode toggles back to
    // Identify (default).
    // Single triggered() handler reads which group member is now checked
    // and propagates the mode to the plot widget.  Using triggered() (not
    // toggled()) and the action group's automatic un-checking eliminates
    // the recursion that the four-way cross-toggling used to cause.
    connect(modeGroup, &QActionGroup::triggered, this,
            [this, actSelect, actZoomIn, actZoomOut, actPan](QAction *act) {
                ProfilePlotWidget::Mode want = ProfilePlotWidget::Mode::Identify;
                if (act == actZoomIn)
                    want = ProfilePlotWidget::Mode::ZoomIn;
                else if (act == actZoomOut)
                    want = ProfilePlotWidget::Mode::ZoomOut;
                else if (act == actPan)
                    want = ProfilePlotWidget::Mode::Pan;
                else
                    want = ProfilePlotWidget::Mode::Identify;
                Q_UNUSED(actSelect);
                m_plot->setMode(want);
            });
    actFit->setToolTip(tr("Fit the full profile with automatic vertical exaggeration"));
    connect(actFit, &QAction::triggered, m_plot, &ProfilePlotWidget::fitToExtent);
    // Display Options dialog — non-modal, QPropertyModel-backed editor
    // for visibility / theming / legend / labels.  Owned by `this` so it
    // disappears with the plot dialog, and given Qt::Tool + StaysOnTop
    // window flags so it floats above the profile plot dialog (which
    // itself stays on top of the main window).  Reusable from the
    // toolbar action and the plot's right-click context menu.
    /**
     * @brief Show a Qt-owned modeless DeleteOnClose profile/options dialog sharing live plot/track
     * state. Takes no arguments and returns no value. Its output-file action reuses an
     * absolute-path result layer or creates/inserts a new one, opens data and removes a failed
     * newly created layer; successful layers join animation/discovery.
     */
    auto openOptionsDialog = [this]() {
        auto *dlg =
            new ProfileOptionsDialog(m_options, m_anim.data(), m_projectWindow.data(), this);
        dlg->setTrackOptions(m_trackOptions); // adds the Attribute Tracks tab
        dlg->setGroundwaterStyle(m_gwStyle); // and the Groundwater tab
        dlg->setAttribute(Qt::WA_DeleteOnClose);
        dlg->setWindowFlags(dlg->windowFlags() | openswmmvis::ui::floatingPanelFlags());
        connect(dlg, &ProfileOptionsDialog::sourcesChanged, this, [this]() {
            populateSourcesPanel();
            rebindSources();
        });
        connect(dlg, &ProfileOptionsDialog::addOutputFileRequested, this,
                [this, dlg](const QString &path) {
                    if (path.isEmpty() || !m_model || !m_anim || !m_projectWindow)
                        return;
                    // De-dup: a layer for this absolute path may already exist on
                    // the project canvas (added previously via "Add SWMM Results"
                    // or another profile-dialog session).  Re-use it rather than
                    // creating a duplicate that the project tree would show twice.
                    const QString canon = QFileInfo(path).absoluteFilePath();
                    SWMMResultsLayer *layer = nullptr;
                    if (m_canvas) {
                        for (OpenSWMMVisLayer *l : m_canvas->layers()) {
                            auto *existing = qobject_cast<SWMMResultsLayer *>(l);
                            if (!existing)
                                continue;
                            if (QFileInfo(existing->resultsFilePath()).absoluteFilePath() ==
                                canon) {
                                layer = existing;
                                break;
                            }
                        }
                    }
                    const bool isNew = (layer == nullptr);
                    if (isNew) {
                        layer = new SWMMResultsLayer(path, m_model.data());
                        layer->setName(QFileInfo(path).fileName());
                        if (m_canvas)
                            m_canvas->addLayer(layer, /*pushUndo=*/true);
                    }
                    QList<QString> warnings, errors;
                    if (!layer->openResults(warnings, errors)) {
                        if (isNew) {
                            if (m_canvas) {
                                const int idx = m_canvas->layers().indexOf(layer);
                                if (idx >= 0)
                                    m_canvas->takeLayer(idx, /*pushUndo=*/false);
                            }
                            delete layer;
                        }
                        return;
                    }
                    if (!m_anim->allLayers().contains(layer))
                        m_anim->addSecondaryLayer(layer);
                    populateSourcesPanel();
                    rebindSources();
                    if (dlg)
                        dlg->refreshSources();
                });
        dlg->show();
        dlg->raise();
        dlg->activateWindow();
    };
    // The panel's foot: what left the toolbar.
    {
        auto *footer = new QWidget;
        auto *footerRow = new QHBoxLayout(footer);
        footerRow->setContentsMargins(0, 0, 0, 0);
        footerRow->addWidget(m_tracksButton);
        auto *showTracks = new QToolButton(footer);
        showTracks->setObjectName(QStringLiteral("showTracks"));
        showTracks->setDefaultAction(m_actShowTracks);
        showTracks->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        showTracks->setAutoRaise(true);
        footerRow->addWidget(showTracks);
        footerRow->addStretch(1);
        m_displayPanel->addFooterWidget(footer);
        auto *allProperties = new QPushButton(tr("All properties…"));
        allProperties->setObjectName(QStringLiteral("allProperties"));
        allProperties->setToolTip(
            tr("The full list of display settings, for anything not shown here"));
        m_displayPanel->addFooterWidget(allProperties);
        connect(allProperties, &QPushButton::clicked, this, openOptionsDialog);
    }
    // The rows: a second view on the options, the groundwater style, the tracks, the runs and the
    // marker and LID switches.
    m_displayRows = new ProfileElementModel(this);
    m_displayRows->watch(m_options, &ProfilePlotOptions::changed);
    m_displayRows->watch(m_gwStyle, &GroundwaterSectionStyle::changed);
    m_displayRows->watch(m_trackOptions, &ProfileAttributeTrackOptions::changed);
    m_displayRows->watch(m_actMapMarker, &QAction::toggled);
    m_displayRows->watch(m_actLidWater, &QAction::toggled);
    m_displayRows->watch(m_actLidHead, &QAction::toggled);
    m_displayPanel->setModel(m_displayRows);
    {
        QVector<ProfileDisplayPanel::Look> looks;
        for (const QString &name : ProfileDisplayRows::networkProfileLooks())
            looks.append({name, ProfileDisplayRows::networkProfileLook(name)});
        m_displayPanel->setLooks(QStringLiteral("network"), looks,
                                 ProfileDisplayRows::networkProfileDefaults());
    }
    // A track added or removed adds or removes its row.
    connect(m_trackOptions, &ProfileAttributeTrackOptions::changed, this,
            &ProfilePlotDialog::refreshDisplayRows);
    connect(m_displayPanel, &ProfileDisplayPanel::removeRequested, this, [this](const QString &id) {
        for (const auto attribute : m_trackOptions->visibleAttributes())
            if (ProfileDisplayRows::trackId(attribute) == id) {
                m_trackOptions->setAttributeVisible(attribute, false);
                return;
            }
        for (const auto &[species, nodeScope] : m_trackOptions->visibleSpeciesTracks())
            if (ProfileDisplayRows::trackId(species, nodeScope) == id) {
                m_trackOptions->setSpeciesTrackVisible(species, nodeScope, false);
                return;
            }
    });
    // A click on the plot or a track opens its row, while the panel is shown. A compared run's
    // HGL opens that run's row.
    connect(m_plot, &ProfilePlotWidget::elementClicked, this, [this](const QString &id, int series) {
        if (!m_displayPanel->isVisible())
            return;
        const QString run = id == QLatin1String("hgl") && series >= 0 &&
                                    series < m_seriesRunIds.size()
                                ? QStringLiteral("run:") + m_seriesRunIds[series]
                                : QString();
        m_displayPanel->selectElement(m_displayRows->ids().contains(run) ? run : id);
    });
    connect(m_tracks, &ProfileAttributeTracksWidget::trackClicked, this, [this](int track) {
        if (m_displayPanel->isVisible())
            m_displayPanel->selectElement(m_trackRowIds.value(track));
    });
    refreshDisplayRows();
    connect(actExport, &QAction::triggered, this, [this]() {
        const QString path = QFileDialog::getSaveFileName(this, tr("Export Profile Plot"),
                                                          QString(), tr("PNG image (*.png)"));
        if (path.isEmpty())
            return;
        // Render the splitter contents — profile plus (when visible) the
        // attribute tracks — so the export matches what the user sees.
        QWidget *target = (m_tracks && m_tracks->isVisible())
                              ? static_cast<QWidget *>(m_profileSplit)
                              : static_cast<QWidget *>(m_plot);
        QPixmap pix(target->size());
        pix.fill(Qt::white);
        target->render(&pix);
        pix.save(path, "PNG");
    });

    // Plot click → main-map selection.  Each click replaces the model
    // layer's selection with the single object.
    connect(m_plot, &ProfilePlotWidget::nodeClicked, this, [this](int pathNodeIdx) {
        if (!m_model)
            return;
        if (pathNodeIdx < 0 || pathNodeIdx >= m_pathStatic.nodes.size())
            return;
        m_model->setSelectedElements(
            {{m_pathStatic.nodes[pathNodeIdx].name, SWMMModelLayer::kKindNode}});
    });
    connect(m_plot, &ProfilePlotWidget::linkClicked, this, [this](int pathLinkIdx) {
        if (!m_model)
            return;
        if (pathLinkIdx < 0 || pathLinkIdx >= m_pathStatic.links.size())
            return;
        m_model->setSelectedElements(
            {{m_pathStatic.links[pathLinkIdx].name, SWMMModelLayer::kKindLink}});
    });
    // Blank-area click in the plot clears the selection on the bound model
    // layer, mirroring the deselect behavior of an empty-area map click.
    connect(m_plot, &ProfilePlotWidget::backgroundClicked, this, [this]() {
        if (!m_model)
            return;
        m_model->setSelectedElementNames({});
    });

    // Reverse direction: main-map (or any other surface) selection →
    // highlight the matching glyphs in the profile plot.
    if (m_model) {
        connect(m_model, &SWMMModelLayer::selectionChanged, m_plot,
                &ProfilePlotWidget::setSelectedElementNames);
        m_plot->setSelectedElementNames(m_model->selectedElementNames());
        // Applied LID edits synchronize the storage depth in the engine.
        // Refresh the snapshot on the GUI queue after that edit completes.
        connect(
            m_model, &SWMMModelLayer::modelEdited, this,
            [this] {
                if (!m_model)
                    return;
                auto route = m_routerPath;
                if (route.nodes.size() != m_pathStatic.nodes.size() ||
                    route.linkIds.size() != m_pathStatic.links.size())
                    return;
                for (int i = 0; i < route.nodes.size(); ++i) {
                    const int index =
                        ProfileNetworkAdapter::findNodeIndex(m_model, m_pathStatic.nodes[i].name);
                    if (index < 0)
                        return;
                    route.nodes[i] = index;
                }
                for (int i = 0; i < route.linkIds.size(); ++i) {
                    const int index =
                        ProfileNetworkAdapter::findLinkIndex(m_model, m_pathStatic.links[i].name);
                    if (index < 0)
                        return;
                    route.linkIds[i] = index;
                }
                auto fresh = ProfileNetworkAdapter::buildPathStaticFromModel(m_model, route);
                if (fresh.nodes.size() != m_pathStatic.nodes.size())
                    return;
                fresh.terrainSamples = m_pathStatic.terrainSamples;
                m_pathStatic = std::move(fresh);
                m_routerPath = route;
                m_plot->setPath(m_pathStatic);
                m_sourceCache.clear();
                m_sourceSeriesCache.clear();
                m_attrCache.clear();
                rebindSources();
                syncTracksAxes();
                rebuildTracks();
            },
            Qt::QueuedConnection);
    }

    // Live terrain refresh — when the user loads, swaps, or changes
    // vertical unit of the active terrain raster, re-sample and repaint.
    if (m_projectWindow) {
        connect(m_projectWindow, &SWMMVisProjectWindow::activeTerrainChanged, this,
                [this](GISRasterLayer *) {
                    rebuildTerrainSamples();
                    m_plot->setPath(m_pathStatic);
                });
        // 2D inundation overlay follows the Analysis toolbar's active 2D
        // results layer (swap / clear / load-after-open all re-sample).
        connect(m_projectWindow, &SWMMVisProjectWindow::active2DResultsLayerChanged, this,
                [this](SWMM2DResultsLayer *) { rebuildSurface2DStations(); });
    }
    // A mesh layer appearing / disappearing flips what `Auto` resolves to
    // (and what an explicit Mesh2D can sample): re-derive the ground line.
    if (m_canvas) {
        /**
         * @brief Resample ground and 2D overlay after a mesh enters/leaves the canvas. Argument
         * `l`: nullable borrowed changed layer; ignores nonmesh types. Returns: no value; resets
         * plot path/toggles and track axes.
         */
        auto onLayersChanged = [this, togglesFromOptions](OpenSWMMVisLayer *l) {
            if (!qobject_cast<SWMM2DMeshLayer *>(l))
                return;
            rebuildTerrainSamples();
            m_plot->setLayerToggles(togglesFromOptions(m_options));
            m_plot->setPath(m_pathStatic);
            syncTracksAxes();
            rebuildSurface2DStations();
        };
        connect(m_canvas, &MapCanvas::layerAdded, this, onLayersChanged);
        connect(m_canvas, &MapCanvas::layerRemoved, this, onLayersChanged);
    }
    rebuildSurface2DStations();

    // Double-click in the plot → zoom the main map to that element.
    /**
     * @brief Set a padded map extent for nondegenerate numeric bounds. Arguments `xMin`, `yMin`,
     * `xMax`, `yMax`: canvas-expected coordinates, minimum strictly below maximum on both axes.
     * Returns: no value; absent canvas/degenerate bounds are ignored, so a point-only node bound
     * does not zoom. Padding is 30 percent plus one coordinate unit.
     */
    auto zoomCanvasToBounds = [this](double xMin, double yMin, double xMax, double yMax) {
        if (!m_canvas)
            return;
        if (xMax <= xMin || yMax <= yMin)
            return;
        const double padX = (xMax - xMin) * 0.30 + 1.0;
        const double padY = (yMax - yMin) * 0.30 + 1.0;
        m_canvas->setExtent(MapExtent(xMin - padX, yMin - padY, xMax + padX, yMax + padY));
    };
    connect(m_plot, &ProfilePlotWidget::nodeDoubleClicked, this,
            [this, zoomCanvasToBounds](int idx) {
                if (!m_model)
                    return;
                if (idx < 0 || idx >= m_routerPath.nodes.size())
                    return;
                double x = 0, y = 0;
                if (!m_model->cachedNodeCoord(m_routerPath.nodes[idx], &x, &y))
                    return;
                zoomCanvasToBounds(x, y, x, y);
            });
    connect(m_plot, &ProfilePlotWidget::linkDoubleClicked, this,
            [this, zoomCanvasToBounds](int idx) {
                if (!m_model)
                    return;
                if (idx < 0 || idx >= m_routerPath.linkIds.size())
                    return;
                const auto poly = m_model->cachedLinkPolyline(m_routerPath.linkIds[idx]);
                if (poly.isEmpty())
                    return;
                double xMin = std::numeric_limits<double>::infinity();
                double yMin = std::numeric_limits<double>::infinity();
                double xMax = -std::numeric_limits<double>::infinity();
                double yMax = -std::numeric_limits<double>::infinity();
                for (const QPointF &v : poly) {
                    xMin = std::min(xMin, v.x());
                    yMin = std::min(yMin, v.y());
                    xMax = std::max(xMax, v.x());
                    yMax = std::max(yMax, v.y());
                }
                zoomCanvasToBounds(xMin, yMin, xMax, yMax);
            });

    // Right-click on a node or link glyph → context menu with "Zoom to on
    // map" + "Properties…".  Both actions select the element on the model
    // layer; "Zoom to" additionally re-centers the main map canvas.  The
    // attribute-panel dock watches the model's selectionChanged signal and
    // populates itself automatically, so "Properties…" is just a select.
    /**
     * @brief Request node-coordinate map zoom for a path index. Argument `idx`: zero-based route
     * node index; invalid/missing cached coordinate is ignored. Returns: no value; point bounds are
     * rejected by zoomCanvasToBounds, so no extent change occurs for that path.
     */
    auto zoomToNode = [this, zoomCanvasToBounds](int idx) {
        if (!m_model)
            return;
        if (idx < 0 || idx >= m_routerPath.nodes.size())
            return;
        double x = 0, y = 0;
        if (!m_model->cachedNodeCoord(m_routerPath.nodes[idx], &x, &y))
            return;
        zoomCanvasToBounds(x, y, x, y);
    };
    /**
     * @brief Request padded zoom to a path link polyline. Argument `idx`: zero-based route link
     * index; invalid/empty geometry is ignored. Returns: no value; horizontal/vertical degenerate
     * bounding boxes are also rejected by the shared zoom helper.
     */
    auto zoomToLink = [this, zoomCanvasToBounds](int idx) {
        if (!m_model)
            return;
        if (idx < 0 || idx >= m_routerPath.linkIds.size())
            return;
        const auto poly = m_model->cachedLinkPolyline(m_routerPath.linkIds[idx]);
        if (poly.isEmpty())
            return;
        double xMin = std::numeric_limits<double>::infinity();
        double yMin = std::numeric_limits<double>::infinity();
        double xMax = -std::numeric_limits<double>::infinity();
        double yMax = -std::numeric_limits<double>::infinity();
        for (const QPointF &v : poly) {
            xMin = std::min(xMin, v.x());
            yMin = std::min(yMin, v.y());
            xMax = std::max(xMax, v.x());
            yMax = std::max(yMax, v.y());
        }
        zoomCanvasToBounds(xMin, yMin, xMax, yMax);
    };
    /**
     * @brief Replace model selection with a path node. Argument `idx`: zero-based static path-node
     * index; invalid/missing model is ignored. Returns: no value; normal selection notifications
     * update other views.
     */
    auto selectNode = [this](int idx) {
        if (!m_model)
            return;
        if (idx < 0 || idx >= m_pathStatic.nodes.size())
            return;
        m_model->setSelectedElements({{m_pathStatic.nodes[idx].name, SWMMModelLayer::kKindNode}});
    };
    /**
     * @brief Replace model selection with a path link. Argument `idx`: zero-based static path-link
     * index; invalid/missing model is ignored. Returns: no value; does not edit geometry.
     */
    auto selectLink = [this](int idx) {
        if (!m_model)
            return;
        if (idx < 0 || idx >= m_pathStatic.links.size())
            return;
        m_model->setSelectedElements({{m_pathStatic.links[idx].name, SWMMModelLayer::kKindLink}});
    };
    // Resolve the project's current flow-units enum into the
    // `openswmmvis::plot::UnitSystem` value the picker menu uses so the
    // attribute labels (ft³/s vs m³/s, etc.) match the rest of the GUI.
    /**
     * @brief Resolve menu units from the project/global FLOW_UNITS. Takes no arguments. Returns:
     * corresponding plot unit-system enum, or US if no provider exists.
     */
    auto resolvePlotUnitSystem = [this]() {
        auto *us = m_projectWindow ? m_projectWindow->unitSystem() : UnitSystem::instance();
        return us ? openswmmvis::plot::unitSystemFromFlowUnits(us->flowUnits())
                  : openswmmvis::plot::UnitSystem::US;
    };
    // Y2b-2 follow-up (amendment D-Y4): the species offered in the picker
    // come from the project's ACTIVE 1D results layer — the same layer the
    // overlay ComparisonPlotDialog will plot against — read live at menu
    // time so a run swap between right-clicks stays honest.
    /**
     * @brief Build a plot picker for the project's currently active 1D results. V0: species
     * from the run's catalog (kind badge, units, 2D-only marked); R4: node/link loads.
     * Argument `kind`: node or link. Argument `units`: label unit system. Argument `parent`:
     * menu owner. Returns: the new menu (createForObjectKind contract).
     */
    auto speciesForMenu = [this](openswmmvis::plot::ObjectRef::Kind kind,
                                 openswmmvis::plot::UnitSystem units, QWidget *parent) -> QMenu * {
        SWMMResultsLayer *rl = m_projectWindow ? m_projectWindow->activeResultsLayer() : nullptr;
        return openswmmvis::ui::AttributePickerMenu::createForObjectKind(
            kind, units, parent,
            openswmmvis::ui::AttributePickerMenu::runCatalog(
                rl, rl ? m_projectWindow->active2DResultsLayer() : nullptr),
            rl ? rl->flowUnits() : -1);
    };

    // Right-click "Plot Time Series…" mirrors the map view: instead of a
    // flat action we expose the same attribute-picker submenu (depth,
    // flow, velocity, … plus an "All attributes" sentinel). The picked
    // attribute is forwarded via plotAttributeRequested, which SWMMVis
    // routes into the ComparisonPlotDialog the same way as map clicks.
    connect(m_plot, &ProfilePlotWidget::nodeRightClicked, this,
            [this, zoomToNode, selectNode, openOptionsDialog, resolvePlotUnitSystem,
             speciesForMenu](int idx, const QPoint &globalPos) {
                if (idx < 0 || idx >= m_pathStatic.nodes.size())
                    return;
                QMenu menu(this);
                QAction *zoomAct = menu.addAction(tr("Zoom to on map"));
                QMenu *plotSubmenu = speciesForMenu(openswmmvis::plot::ObjectRef::Kind::Node,
                                                    resolvePlotUnitSystem(), &menu);
                if (plotSubmenu) {
                    plotSubmenu->setTitle(tr("Plot Time Series…"));
                    plotSubmenu->setIcon(
                        openswmmvis::ui::IconFactory::icon(QStringLiteral("Chart")));
                    menu.addMenu(plotSubmenu);
                }
                QAction *propAct = menu.addAction(tr("Properties…"));
                QAction *chosen = menu.exec(globalPos);
                if (!chosen)
                    return;
                if (chosen == zoomAct) {
                    selectNode(idx);
                    zoomToNode(idx);
                } else if (chosen == propAct) {
                    openOptionsDialog();
                } else if (plotSubmenu && chosen->parent() == plotSubmenu) {
                    selectNode(idx);
                    SWMMObjectRef ref;
                    ref.objectType = SWMMObjectRef::Node;
                    ref.name = m_pathStatic.nodes[idx].name;
                    // descriptorFrom tells fixed / species / sentinel apart —
                    // attributeFrom would read a species action as the sentinel.
                    emit plotAttributeRequested(
                        ref, openswmmvis::ui::AttributePickerMenu::descriptorFrom(chosen));
                }
            });
    connect(m_plot, &ProfilePlotWidget::linkRightClicked, this,
            [this, zoomToLink, selectLink, openOptionsDialog, resolvePlotUnitSystem,
             speciesForMenu](int idx, const QPoint &globalPos) {
                if (idx < 0 || idx >= m_pathStatic.links.size())
                    return;
                QMenu menu(this);
                QAction *zoomAct = menu.addAction(tr("Zoom to on map"));
                QMenu *plotSubmenu = speciesForMenu(openswmmvis::plot::ObjectRef::Kind::Link,
                                                    resolvePlotUnitSystem(), &menu);
                if (plotSubmenu) {
                    plotSubmenu->setTitle(tr("Plot Time Series…"));
                    plotSubmenu->setIcon(
                        openswmmvis::ui::IconFactory::icon(QStringLiteral("Chart")));
                    menu.addMenu(plotSubmenu);
                }
                QAction *propAct = menu.addAction(tr("Properties…"));
                QAction *chosen = menu.exec(globalPos);
                if (!chosen)
                    return;
                if (chosen == zoomAct) {
                    selectLink(idx);
                    zoomToLink(idx);
                } else if (chosen == propAct) {
                    openOptionsDialog();
                } else if (plotSubmenu && chosen->parent() == plotSubmenu) {
                    selectLink(idx);
                    SWMMObjectRef ref;
                    ref.objectType = SWMMObjectRef::Link;
                    ref.name = m_pathStatic.links[idx].name;
                    // descriptorFrom tells fixed / species / sentinel apart —
                    // attributeFrom would read a species action as the sentinel.
                    emit plotAttributeRequested(
                        ref, openswmmvis::ui::AttributePickerMenu::descriptorFrom(chosen));
                }
            });
    // Right-click on blank profile background still shows a context menu
    // — Properties remains available, but the element-specific Zoom item
    // is grayed out since there's no element under the cursor.
    connect(m_plot, &ProfilePlotWidget::backgroundRightClicked, this,
            [this, openOptionsDialog](const QPoint &globalPos) {
                QMenu menu(this);
                QAction *zoomAct = menu.addAction(tr("Zoom to on map"));
                QAction *propAct = menu.addAction(tr("Properties…"));
                zoomAct->setEnabled(false);
                QAction *chosen = menu.exec(globalPos);
                if (chosen == propAct) {
                    openOptionsDialog();
                }
            });

    // Indeterminate loading bar shown while a worker thread fetches
    // per-source NodeHead / NodeDepth / LinkVelocity series from each
    // open `.out` file.  Hidden when idle.
    m_loadingBar = new QProgressBar(this);
    m_loadingBar->setRange(0, 0); // busy indicator
    m_loadingBar->setTextVisible(true);
    m_loadingBar->setFormat(tr("Loading source data…"));
    m_loadingBar->setVisible(false);
    root->addWidget(m_loadingBar);

    // Source-toggle wiring happens per-action inside populateSourcesPanel().
}

// ---------------------------------------------------------------------------
// Sources panel
// ---------------------------------------------------------------------------

void ProfilePlotDialog::populateSourcesPanel()
{
    if (!m_sourceMenu)
        return;
    m_sourceMenu->clear();
    m_actionLayer.clear();

    const QList<SWMMResultsLayer *> layers = openswmmvis::ui::profileResultSources(
        m_anim.data(), m_projectWindow.data(), m_canvas.data());

    // Read persisted per-layer visibility / color / name / style from
    // QSettings.  Same key scheme the ProfileOptionsDialog Sources tab
    // uses so the two surfaces stay coherent — toggling either updates
    // the other after a populateSourcesPanel pass.
    //
    // We need per-layer access to the QSettings *array entry* (so the
    // per-source style helper can read its eight sub-keys), so build a
    // file → layer map first and apply style in-stream.  Visibility is
    // stashed in a parallel map and read out at action-creation time.
    QHash<QString, SWMMResultsLayer *> layerByFile;
    for (SWMMResultsLayer *layer : layers) {
        if (!layer)
            continue;
        layerByFile.insert(layer->resultsFilePath(), layer);
    }
    QHash<QString, bool> visibilityByFile;
    {
        QString projectKey = QStringLiteral("default");
        if (m_projectWindow && m_projectWindow->modelLayer()) {
            const QString p = m_projectWindow->modelLayer()->modelFilePath();
            if (!p.isEmpty())
                projectKey = p;
        }
        QSettings settings;
        settings.beginGroup(QStringLiteral("ProfilePlot/Comparison/") + projectKey);
        const int n = settings.beginReadArray(QStringLiteral("sources"));
        for (int i = 0; i < n; ++i) {
            settings.setArrayIndex(i);
            const QString fp = settings.value(QStringLiteral("file")).toString();
            if (fp.isEmpty())
                continue;
            visibilityByFile.insert(fp, settings.value(QStringLiteral("visible"), true).toBool());
            SWMMResultsLayer *layer = layerByFile.value(fp, nullptr);
            if (!layer)
                continue;
            // Color & name first so the per-source style helper sees the
            // final categorical color if it needs to derive defaults.
            const QString colorName = settings.value(QStringLiteral("color")).toString();
            if (!colorName.isEmpty()) {
                QColor c(colorName);
                if (c.isValid())
                    layer->setProfileLineColor(c);
            }
            const QString name = settings.value(QStringLiteral("name")).toString();
            if (!name.isEmpty())
                layer->setScenarioName(name);
            // Per-source HGL/EGL/Max-HGL/Max-EGL pens & brushes.
            layer->readProfileStyle(settings);
        }
        settings.endArray();
        settings.endGroup();
    }

    int total = 0;
    int checked = 0;
    for (SWMMResultsLayer *layer : layers) {
        if (!layer)
            continue;
        // Visibility default = checked.
        const bool visibleInit = visibilityByFile.value(layer->resultsFilePath(), true);
        const QString label = layer->scenarioName().isEmpty()
                                  ? QFileInfo(layer->resultsFilePath()).completeBaseName()
                                  : layer->scenarioName();
        auto *act = m_sourceMenu->addAction(chipIcon(layer->profileLineColor()), label);
        act->setCheckable(true);
        act->setChecked(visibleInit);
        if (visibleInit)
            ++checked;
        act->setToolTip(layer->resultsFilePath());
        m_actionLayer.insert(act, layer);
        connect(act, &QAction::toggled, this, &ProfilePlotDialog::onSourceActionToggled);
        // Walk the parent chain to find the SWMMVisProjectWindow that
        // owns this layer (Layer → ModelLayer → ProjectWindow).  This
        // may be the dialog's primary or a foreign project — either way
        // we want to drop the source if that project closes.
        for (QObject *o = layer; o; o = o->parent()) {
            if (auto *pw = qobject_cast<SWMMVisProjectWindow *>(o)) {
                subscribeProjectClose(pw);
                break;
            }
        }
        // Belt-and-suspenders: also watch the layer itself.  If it is
        // destroyed by some path other than a project-window close
        // (e.g. the user manually removes a result layer from the
        // project), drop its menu entry so the dialog never re-binds a
        // dead pointer.  Captured `act` is the menu-owned QAction.
        connect(layer, &QObject::destroyed, this, [this, act](QObject *) {
            m_actionLayer.remove(act);
            if (m_sourceMenu)
                m_sourceMenu->removeAction(act);
            delete act;
            if (m_sourceButton) {
                int t = 0, on = 0;
                for (auto it = m_actionLayer.begin(); it != m_actionLayer.end(); ++it) {
                    ++t;
                    if (it.key()->isChecked())
                        ++on;
                }
                m_sourceButton->setText(tr("Sources (%1/%2)").arg(on).arg(t));
            }
            rebindSources();
        });
        ++total;
    }
    m_sourceButton->setText(tr("Sources (%1/%2)").arg(checked).arg(total));

    // The source set defines which species the Tracks menu can offer.
    refreshTracksMenuSpecies();
    refreshDisplayRows(); // and which runs the Display panel compares
}

void ProfilePlotDialog::subscribeProjectClose(SWMMVisProjectWindow *pw)
{
    if (!pw)
        return;
    if (m_observedProjects.contains(pw))
        return; // already wired
    m_observedProjects.insert(pw);
    connect(pw, &SWMMVisProjectWindow::aboutToClose, this,
            [this, pw] { onObservedProjectAboutToClose(pw); });
}

void ProfilePlotDialog::onObservedProjectAboutToClose(SWMMVisProjectWindow *pw)
{
    if (!pw)
        return;
    // Sever every connection between us and this project window so any
    // signals queued later in the project's teardown become no-ops.
    disconnect(pw, nullptr, this, nullptr);
    m_observedProjects.remove(pw);

    if (pw == m_projectWindow) {
        // The dialog's primary project is going away: every back-pointer
        // owned by that project (model layer, canvas) is about to die.
        // Drop them now and close; the dock disposes of this tab.
        setPlotActive(false);
        ++m_loadCookie;
        ++m_trackLoadCookie;
        m_projectWindow = nullptr;
        m_canvas = nullptr;
        m_model = nullptr;
        close();
        return;
    }

    // A secondary source project is closing.  Drop every menu action
    // whose layer descends from it, rebuild the button-summary text,
    // and rebind (which re-issues the worker thread fetch against the
    // remaining live sources).  QPointer in m_actionLayer auto-nulls
    // when the layer is freed; we use it here to compute ownership now,
    // while everything is still alive.
    QList<QAction *> toDrop;
    for (auto it = m_actionLayer.begin(); it != m_actionLayer.end(); ++it) {
        QPointer<SWMMResultsLayer> layer = it.value();
        if (!layer) {
            toDrop.push_back(it.key());
            continue;
        }
        for (QObject *o = layer.data(); o; o = o->parent()) {
            if (o == pw) {
                toDrop.push_back(it.key());
                break;
            }
        }
    }
    for (QAction *act : toDrop) {
        m_actionLayer.remove(act);
        if (m_sourceMenu)
            m_sourceMenu->removeAction(act);
        delete act;
    }
    if (m_sourceButton) {
        int total = 0, on = 0;
        for (auto it = m_actionLayer.begin(); it != m_actionLayer.end(); ++it) {
            ++total;
            if (it.key()->isChecked())
                ++on;
        }
        m_sourceButton->setText(tr("Sources (%1/%2)").arg(on).arg(total));
    }
    rebindSources();
}

void ProfilePlotDialog::onSourceActionToggled()
{
    // Update the button's summary text.
    int total = 0, on = 0;
    for (auto it = m_actionLayer.begin(); it != m_actionLayer.end(); ++it) {
        ++total;
        if (it.key()->isChecked())
            ++on;
    }
    if (m_sourceButton)
        m_sourceButton->setText(tr("Sources (%1/%2)").arg(on).arg(total));

    // Persist the new visibility set under the same key the Sources tab
    // reads, so opening the Display Options dialog now reflects the
    // toolbar's state and vice versa.
    QString projectKey = QStringLiteral("default");
    if (m_projectWindow && m_projectWindow->modelLayer()) {
        const QString p = m_projectWindow->modelLayer()->modelFilePath();
        if (!p.isEmpty())
            projectKey = p;
    }
    QSettings settings;
    settings.beginGroup(QStringLiteral("ProfilePlot/Comparison/") + projectKey);
    settings.remove(QStringLiteral("sources"));
    settings.beginWriteArray(QStringLiteral("sources"));
    int idx = 0;
    for (auto it = m_actionLayer.begin(); it != m_actionLayer.end(); ++it) {
        QPointer<SWMMResultsLayer> layer = it.value();
        if (!layer)
            continue;
        const QString fp = layer->resultsFilePath();
        if (fp.isEmpty())
            continue;
        settings.setArrayIndex(idx++);
        settings.setValue(QStringLiteral("file"), fp);
        settings.setValue(QStringLiteral("visible"), it.key()->isChecked());
        settings.setValue(QStringLiteral("color"), layer->profileLineColor().name());
        settings.setValue(QStringLiteral("name"), layer->scenarioName());
        // Per-source HGL/EGL/Max-HGL/Max-EGL pens + brushes — same key
        // names the Display Options Sources tab writes, so the two
        // surfaces share the persistence record.
        layer->writeProfileStyle(settings);
    }
    settings.endArray();
    settings.endGroup();

    rebindSources();
    if (m_displayRows)
        m_displayRows->refresh(); // a run's eye or pen
}

// ---------------------------------------------------------------------------
// Re-bind / refresh
// ---------------------------------------------------------------------------

void ProfilePlotDialog::refreshDisplayRows()
{
    if (!m_displayRows)
        return;
    const QList<QAction *> sourceActions =
        m_sourceMenu ? m_sourceMenu->actions() : QList<QAction *>();
    QVector<QPair<QAction *, QPointer<SWMMResultsLayer>>> runs;
    for (QAction *act : sourceActions)
        if (QPointer<SWMMResultsLayer> layer = m_actionLayer.value(act))
            runs.append({act, layer});
    QStringList key{m_hasGroundwater ? QStringLiteral("groundwater") : QString(),
                    m_haveLid ? QStringLiteral("lid") : QString()};
    for (const auto &[act, layer] : std::as_const(runs))
        key << QStringLiteral("run:") + layer->resultsFilePath() + QChar(0x1f) + act->text();
    for (const auto attribute : m_trackOptions->visibleAttributes())
        key << ProfileDisplayRows::trackId(attribute);
    for (const auto &[species, nodeScope] : m_trackOptions->visibleSpeciesTracks())
        key << ProfileDisplayRows::trackId(species, nodeScope);
    if (key == m_displayRowsKey)
        return; // the same rows; their values refresh through the watched signals
    m_displayRowsKey = key;

    ProfileDisplayRows::NetworkProfileAccess access;
    access.options = m_options;
    access.groundwater = m_hasGroundwater ? m_gwStyle : nullptr;
    access.tracks = m_trackOptions;
    if (runs.size() > 1) // one run has no comparison to style
        for (const auto &[act, layer] : std::as_const(runs)) {
            ProfileDisplayRows::NetworkRun run;
            run.id = layer->resultsFilePath();
            run.name = act->text();
            const QPointer<QAction> action(act);
            const QPointer<SWMMResultsLayer> source(layer);
            run.shown = [action] { return action && action->isChecked(); };
            run.setShown = [action](bool on) {
                if (action)
                    action->setChecked(on);
            };
            run.pen = [source] { return source ? source->profileHglLinePen() : QPen(); };
            run.setPen = [this, source](const QPen &pen) {
                if (!source)
                    return;
                source->setProfileHglLinePen(pen);
                onSourceActionToggled(); // saves each run's style, then rebinds
            };
            access.runs.append(run);
        }
    if (m_haveLid) {
        access.lidWaterShown = [this] { return m_actLidWater->isChecked(); };
        access.setLidWaterShown = [this](bool on) { m_actLidWater->setChecked(on); };
        access.lidHeadShown = [this] { return m_actLidHead->isChecked(); };
        access.setLidHeadShown = [this](bool on) { m_actLidHead->setChecked(on); };
    }
    access.markerShown = [this] { return m_actMapMarker && m_actMapMarker->isChecked(); };
    access.setMarkerShown = [this](bool on) {
        if (m_actMapMarker)
            m_actMapMarker->setChecked(on);
    };
    m_displayRows->setElements(ProfileDisplayRows::networkProfile(access));
}

bool ProfilePlotDialog::pushEditedPlotStylesToSources()
{
    if (!m_options)
        return false;

    // First call after the options object is bound records the baseline; it
    // must not restyle anything, or simply opening the dialog would stamp the
    // plot-level defaults over every source's saved style.
    const bool seeding = !m_lastPlotStyle.seeded;

    struct Entry {
        const QPen *pen; // exactly one of pen / brush is set
        const QBrush *brush;
        QPen *lastPen;
        QBrush *lastBrush;
        void (SWMMResultsLayer::*setPen)(const QPen &);
        void (SWMMResultsLayer::*setBrush)(const QBrush &);
    };
    const QPen hglPen = m_options->hglLinePen();
    const QBrush hglBrush = m_options->hglFillBrush();
    const QPen eglPen = m_options->eglLinePen();
    const QPen mHglPen = m_options->maxHglLinePen();
    const QBrush mHglBrush = m_options->maxHglFillBrush();
    const QPen mEglPen = m_options->maxEglLinePen();

    const Entry entries[] = {
        {&hglPen, nullptr, &m_lastPlotStyle.hglLinePen, nullptr,
         &SWMMResultsLayer::setProfileHglLinePen, nullptr},
        {nullptr, &hglBrush, nullptr, &m_lastPlotStyle.hglFillBrush, nullptr,
         &SWMMResultsLayer::setProfileHglFillBrush},
        {&eglPen, nullptr, &m_lastPlotStyle.eglLinePen, nullptr,
         &SWMMResultsLayer::setProfileEglLinePen, nullptr},
        {&mHglPen, nullptr, &m_lastPlotStyle.maxHglLinePen, nullptr,
         &SWMMResultsLayer::setProfileMaxHglLinePen, nullptr},
        {nullptr, &mHglBrush, nullptr, &m_lastPlotStyle.maxHglFillBrush, nullptr,
         &SWMMResultsLayer::setProfileMaxHglFillBrush},
        {&mEglPen, nullptr, &m_lastPlotStyle.maxEglLinePen, nullptr,
         &SWMMResultsLayer::setProfileMaxEglLinePen, nullptr},
    };

    // Every source currently listed, checked or not — an unchecked source the
    // user re-enables later should come back with the style they last set.
    QVector<QPointer<SWMMResultsLayer>> layers;
    const auto actions = m_sourceMenu ? m_sourceMenu->actions() : QList<QAction *>();
    for (QAction *act : actions) {
        QPointer<SWMMResultsLayer> l = m_actionLayer.value(act);
        if (l)
            layers.push_back(l);
    }

    bool pushedAny = false;
    for (const Entry &e : entries) {
        const bool changed = e.pen ? (*e.lastPen != *e.pen) : (*e.lastBrush != *e.brush);
        if (e.pen)
            *e.lastPen = *e.pen;
        else
            *e.lastBrush = *e.brush;
        if (seeding || !changed)
            continue;

        for (const QPointer<SWMMResultsLayer> &l : layers) {
            if (!l)
                continue;
            if (e.pen)
                (l.data()->*e.setPen)(*e.pen);
            else
                (l.data()->*e.setBrush)(*e.brush);
            pushedAny = true;
        }
    }
    m_lastPlotStyle.seeded = true;
    return pushedAny;
}

void ProfilePlotDialog::rebindSources()
{
    // Even clearing the source set supersedes a worker already in flight.
    const int cookie = ++m_loadCookie;
    refreshLidWaterStates();
    if (!m_sourceMenu) {
        m_seriesRunIds.clear();
        m_plot->setSeries({});
        return;
    }

    // Collect per-layer job parameters on the GUI thread (safe to read
    // QObjects), hand the fetch + compute off to a worker thread.  Each
    // layer is fetched once; the resulting SourceDerived is shared across
    // every (layer × output) series for that layer.
    struct Job {
        QString sourceId;
        QString runId; ///< the results file: the Display panel's "run:<file>" row
        QColor color;
        // Identity only (cache key): the worker never dereferences it. What
        // the fetch reads from the layer is captured in `plan` right here.
        SWMMResultsLayer *layer = nullptr;
        ProfileSourceFetcher::FetchPlan plan;
        QPen hglLinePen;
        QBrush hglFillBrush;
        QPen eglLinePen;
        QPen maxHglLinePen;
        QBrush maxHglFillBrush;
        QPen maxEglLinePen;
    };
    QVector<Job> jobs;
    const auto actions = m_sourceMenu->actions();
    for (QAction *act : actions) {
        if (!act || !act->isChecked())
            continue;
        QPointer<SWMMResultsLayer> layer = m_actionLayer.value(act);
        if (!layer)
            continue;
        // Subscribe before the first fetch: a live/file open can complete
        // while that fetch is still returning an empty series.
        ensureCacheInvalidationWired(layer);
        Job j;
        j.sourceId = layer->scenarioName().isEmpty()
                         ? QFileInfo(layer->resultsFilePath()).completeBaseName()
                         : layer->scenarioName();
        j.runId = layer->resultsFilePath();
        j.color = layer->profileLineColor();
        j.layer = layer.data();
        j.plan = ProfileSourceFetcher::plan(layer, m_pathStatic);
        j.hglLinePen = layer->profileHglLinePen();
        j.hglFillBrush = layer->profileHglFillBrush();
        j.eglLinePen = layer->profileEglLinePen();
        j.maxHglLinePen = layer->profileMaxHglLinePen();
        j.maxHglFillBrush = layer->profileMaxHglFillBrush();
        j.maxEglLinePen = layer->profileMaxEglLinePen();
        jobs.push_back(j);
    }
    if (jobs.isEmpty()) {
        m_seriesRunIds.clear();
        m_plot->setSeries({});
        if (m_loadingBar)
            m_loadingBar->setVisible(false);
        return;
    }

    // Snapshot the user's per-output preferences from the options object
    // so the worker thread can build the right series subset.  Default
    // EGL visibility tracks `currentEgl`, Max HGL band tracks
    // `maxHglBand`, etc. — matches the pre-refactor visual behavior.
    const bool optCurrentHglLine = m_options->currentHglLine();
    const bool optCurrentHglFill = m_options->currentHglFill();
    const bool optCurrentEgl = m_options->currentEgl();
    const bool optMaxHglBand = m_options->maxHglBand();
    const bool optMaxHglLine = m_options->maxHglLine();
    const bool optMaxEglLine = m_options->maxEglLine();

    if (m_loadingBar)
        m_loadingBar->setVisible(true);

    const auto pathSnapshot = m_pathStatic;
    const double gravity = ProfileBuilder::kGravityFps2;
    // Snapshot the cache to hand to the worker by value — shared_ptrs
    // refcount up so the worker safely reads the cached `SourceDerived`
    // even if the GUI thread evicts the entry mid-flight. Anything the
    // worker fetches anew is returned via `RebindResult::freshEntries`
    // and merged into the live cache on the GUI thread.
    const auto cacheSnapshot = m_sourceCache;

    struct RebindResult {
        QVector<ProfilePlotWidget::SeriesBinding> bindings;
        QStringList runIds; ///< per binding, its Job::runId
        QHash<SWMMResultsLayer *, std::shared_ptr<ProfileBuilder::SourceDerived>> freshEntries;
        QHash<SWMMResultsLayer *, std::shared_ptr<ProfileBuilder::SourceSeries>> freshSeries;
    };

    ++m_rebindsInFlight;
    auto future = QtConcurrent::run([jobs, pathSnapshot, gravity, cacheSnapshot, optCurrentHglLine,
                                     optCurrentHglFill, optCurrentEgl, optMaxHglBand, optMaxHglLine,
                                     optMaxEglLine]() -> RebindResult {
        using K = ProfileBuilder::OutputKind;
        RebindResult result;
        result.bindings.reserve(jobs.size() * 4);
        for (const Job &j : jobs) {
            if (!j.layer)
                continue;
            // Cache hit → reuse the previously-computed derived series
            // without touching the .out file. Cache miss → fetch + compute
            // and return the new entry so the GUI thread can store it.
            std::shared_ptr<ProfileBuilder::SourceDerived> derived;
            const auto cacheIt = cacheSnapshot.constFind(j.layer);
            if (cacheIt != cacheSnapshot.constEnd() && *cacheIt) {
                derived = *cacheIt;
            } else {
                auto series = std::make_shared<ProfileBuilder::SourceSeries>(
                    ProfileSourceFetcher::fetch(j.plan, pathSnapshot, j.sourceId));
                derived = std::make_shared<ProfileBuilder::SourceDerived>(
                    ProfileBuilder::compute(pathSnapshot, *series, gravity));
                result.freshEntries.insert(j.layer, derived);
                result.freshSeries.insert(j.layer, series);
            }

            /**
             * @brief Append one binding in a worker-local rebind result. Argument `kind`: hydraulic
             * output kind. Argument `suffix`: translated label suffix. Argument `visible`: display
             * flag. Arguments `pen`, `brush`: styles copied into the binding. Returns: no value;
             * shares immutable-in-this-worker derived data without modifying GUI widgets.
             */
            auto pushSeries = [&](K kind, const QString &suffix, bool visible, const QPen &pen,
                                  const QBrush &brush) {
                ProfilePlotWidget::SeriesBinding b;
                b.label = j.sourceId + QStringLiteral(" — ") + suffix;
                b.color = j.color;
                b.kind = kind;
                b.derived = derived;
                b.pen = pen;
                b.brush = brush;
                b.visible = visible;
                result.bindings.push_back(b);
                result.runIds.push_back(j.runId);
            };

            // HGL — split into independent line + fill toggles. Series
            // is visible whenever either is on (legend still shows one
            // HGL entry); the widget gates paintHglFill on
            // currentHglFill and the HGL branch of paintSeriesCurrentLine
            // on currentHglLine. Pen / brush are neutralized to NoPen /
            // NoBrush when their toggle is off so the legend swatch
            // reflects exactly what's drawn (paintLegend reads
            // pen.style() / brush.style()).
            {
                QPen linePen = j.hglLinePen;
                QBrush fillBrush = j.hglFillBrush;
                if (!optCurrentHglLine)
                    linePen.setStyle(Qt::NoPen);
                if (!optCurrentHglFill)
                    fillBrush.setStyle(Qt::NoBrush);
                pushSeries(K::HGL, QObject::tr("HGL"), optCurrentHglLine || optCurrentHglFill,
                           linePen, fillBrush);
            }
            // EGL — current line only.  No fill: the velocity-head band
            // sits above the HGL but isn't a physically-meaningful water
            // region, so EGL exposes no fill style and renders as line
            // only. NoBrush keeps the legend swatch line-only too.
            pushSeries(K::EGL, QObject::tr("EGL"), optCurrentEgl, j.eglLinePen, QBrush());
            // Max HGL — envelope band + line.  Brush controls band fill;
            // pen controls outline.  When the user wants band-only, the
            // outline pen comes through as NoPen from settings; vice-
            // versa for line-only.
            {
                QPen pen = j.maxHglLinePen;
                QBrush brush = j.maxHglFillBrush;
                if (!optMaxHglLine)
                    pen.setStyle(Qt::NoPen);
                if (!optMaxHglBand)
                    brush.setStyle(Qt::NoBrush);
                pushSeries(K::MaxHGL, QObject::tr("Max HGL"), optMaxHglBand || optMaxHglLine, pen,
                           brush);
            }
            // Max EGL — line only; no fill option exposed (the band has
            // no physical meaning, so brush stays NoBrush always).
            {
                QPen pen = j.maxEglLinePen;
                if (!optMaxEglLine)
                    pen.setStyle(Qt::NoPen);
                pushSeries(K::MaxEGL, QObject::tr("Max EGL"), optMaxEglLine, pen, QBrush());
            }
        }
        return result;
    });

    // Jobs carry raw layer keys; a layer deleted while the worker ran must not
    // be cached or wired on return.
    QHash<SWMMResultsLayer *, QPointer<SWMMResultsLayer>> liveLayers;
    for (const Job &j : jobs)
        liveLayers.insert(j.layer, QPointer<SWMMResultsLayer>(j.layer));
    auto *watcher = new QFutureWatcher<RebindResult>(this);
    connect(watcher, &QFutureWatcher<RebindResult>::finished, this,
            [this, watcher, cookie, liveLayers]() {
        --m_rebindsInFlight;
        if (cookie == m_loadCookie) {
            const RebindResult r = watcher->result();
            // Merge newly-fetched entries into the live cache and wire
            // invalidation signals for each so future option toggles
            // hit the cache instead of refetching.
            for (auto it = r.freshEntries.constBegin(); it != r.freshEntries.constEnd(); ++it) {
                if (!liveLayers.value(it.key()))
                    continue;
                m_sourceCache.insert(it.key(), it.value());
                m_sourceSeriesCache.insert(it.key(), r.freshSeries.value(it.key()));
                ensureCacheInvalidationWired(it.key());
            }
            m_seriesRunIds = r.runIds;
            m_plot->setSeries(r.bindings);
            if (m_loadingBar)
                m_loadingBar->setVisible(false);
            // Re-push the current cursor so the animated line lands on
            // the right period.
            if (m_anim) {
                if (auto *primary = m_anim->primaryLayer())
                    onAnimationTimeChanged(primary->currentDateTime());
            }
            // setSeries recomputed the profile's bounds/virtual table —
            // re-share the axes and rebuild the tracks pane against the
            // (possibly changed) checked-source set.
            syncTracksAxes();
            rebuildTracks();
        }
        // periodsAppended can arrive during a fetch, including the final
        // live update. Catch up once no worker can still read these arrays;
        // waiting for another producer tick would leave the profile stale.
        if (m_rebindsInFlight == 0) {
            const auto layers = m_sourceSeriesCache.keys();
            for (auto *layer : layers) {
                const auto series = m_sourceSeriesCache.value(layer);
                if (series && series->periodCount < layer->totalTimeSteps())
                    appendLivePeriods(layer);
            }
        }
        watcher->deleteLater();
    });
    watcher->setFuture(future);
}

void ProfilePlotDialog::invalidateSourceCacheFor(SWMMResultsLayer *layer)
{
    if (!layer)
        return;
    m_sourceCache.remove(layer);
    m_sourceSeriesCache.remove(layer);
    // Attribute-tracks cache entries for this layer are equally stale.
    for (auto it = m_attrCache.begin(); it != m_attrCache.end();) {
        if (it.key().first == layer)
            it = m_attrCache.erase(it);
        else
            ++it;
    }
}

void ProfilePlotDialog::ensureCacheInvalidationWired(SWMMResultsLayer *layer)
{
    if (!layer)
        return;
    if (m_cacheWired.contains(layer))
        return;
    m_cacheWired.insert(layer);

    // New `.out` opened on this layer (re-run, "Open Results", etc.) →
    // the cached SourceDerived is now stale — and the run's species list
    // may have changed, so the Tracks menu's species entries follow.
    connect(layer, &SWMMResultsLayer::resultsOpened, this, [this, layer]() {
        invalidateSourceCacheFor(layer);
        refreshTracksMenuSpecies();
        rebindSources();
    });
    // Layer pointed at a different results file.
    connect(layer, &SWMMResultsLayer::resultsFilePathChanged, this,
            [this, layer]() { invalidateSourceCacheFor(layer); });
    // Live 1D results: the run is still writing this layer's .out and new
    // periods just became readable — append them in place rather than
    // dropping the cache (which would refetch the whole file every tick).
    connect(layer, &SWMMResultsLayer::periodsAppended, this,
            [this, layer](int, int) { appendLivePeriods(layer); });
    connect(layer, &SWMMResultsLayer::resultsFinalized, this,
            [this, layer]() { appendLivePeriods(layer); });
    // Layer destroyed → drop the cache entry AND the wired flag so the
    // hash never holds a dangling key.
    connect(layer, &QObject::destroyed, this, [this, layer]() {
        invalidateSourceCacheFor(layer); // source + attribute caches
        m_cacheWired.remove(layer);
        // Discard any in-flight fetch: its result hash is keyed by
        // this (now dangling) raw pointer, and merging it would both
        // cache a dead key and re-wire signals on a destroyed
        // object. The next rebind/rebuild starts clean.
        ++m_loadCookie;
        ++m_trackLoadCookie;
    });
}

void ProfilePlotDialog::appendLivePeriods(SWMMResultsLayer *layer)
{
    if (!layer || !m_plot)
        return;
    refreshLidWaterStates();
    // A worker may be reading the cached SourceDerived right now; mutating
    // it here would race. The last fetch completion catches up from
    // series.periodCount even when this was the final producer tick.
    if (m_rebindsInFlight > 0)
        return;

    auto series = m_sourceSeriesCache.value(layer);
    auto derived = m_sourceCache.value(layer);
    if (!series || !derived) {
        // Nothing cached (layer not checked as a source yet, or evicted):
        // a full rebind is the correct path and is cheap for a short file.
        invalidateSourceCacheFor(layer);
        rebindSources();
        return;
    }

    const bool grew = ProfileSourceFetcher::appendTail(layer, m_pathStatic, *series) &&
                      ProfileBuilder::appendPeriods(m_pathStatic, *series,
                                                    ProfileBuilder::kGravityFps2, *derived);
    if (!grew) {
        invalidateSourceCacheFor(layer);
        rebindSources();
        return;
    }

    // Every SeriesBinding holds a shared_ptr to the derived we just grew;
    // re-set the same bindings so the widget refits its bounds and repaints.
    m_plot->setSeries(m_plot->series());
    syncTracksAxes();
    // Attribute tracks read their own series from the layer — drop this
    // layer's cached tracks so the pane re-reads the grown file. The re-read
    // is a full-range fetch of every visible track, so it is throttled to one
    // per 2 s (leading edge): a 1 Hz run used to refetch everything per tick,
    // O(periods) each, i.e. quadratic over the run.
    /**
     * @brief Invalidate one source attribute cache and start a tracks refresh. Argument `l`:
     * borrowed layer identity used for key comparison. Returns: no value; source hydraulic caches
     * are retained.
     */
    auto dropAndRebuild = [this](SWMMResultsLayer *l) {
        for (auto it = m_attrCache.begin(); it != m_attrCache.end();) {
            if (it.key().first == l)
                it = m_attrCache.erase(it);
            else
                ++it;
        }
        rebuildTracks();
    };
    if (!m_liveTracksWired) {
        m_liveTracksWired = true;
        m_liveTracksThrottle.setSingleShot(true);
        m_liveTracksThrottle.setInterval(2000);
        connect(&m_liveTracksThrottle, &QTimer::timeout, this, [this, dropAndRebuild]() {
            if (!m_liveTracksPending || !m_liveTracksLayer)
                return;
            m_liveTracksPending = false;
            dropAndRebuild(m_liveTracksLayer.data());
            m_liveTracksThrottle.start();
        });
    }
    m_liveTracksLayer = layer;
    if (m_liveTracksThrottle.isActive()) {
        m_liveTracksPending = true;
        return;
    }
    dropAndRebuild(layer);
    m_liveTracksThrottle.start();
}

// ---------------------------------------------------------------------------
// Animation-cursor sync
// ---------------------------------------------------------------------------

SWMM2DMeshLayer *ProfilePlotDialog::firstMeshLayer() const
{
    if (!m_canvas)
        return nullptr;
    for (OpenSWMMVisLayer *l : m_canvas->layers())
        if (auto *m = qobject_cast<SWMM2DMeshLayer *>(l))
            return m;
    return nullptr;
}

ProfilePlotOptions::GroundSource ProfilePlotDialog::resolvedGroundSource() const
{
    using GS = ProfilePlotOptions::GroundSource;
    const GS s = m_options ? m_options->groundSource() : GS::Auto;
    if (s != GS::Auto)
        return s;
    return firstMeshLayer() ? GS::Mesh2D : GS::NodeRims;
}

void ProfilePlotDialog::rebuildTerrainSamples()
{
    using GS = ProfilePlotOptions::GroundSource;
    m_pathStatic.terrainSamples.clear();
    if (m_groundMesh)
        disconnect(m_groundMesh.data(), nullptr, this, nullptr);
    m_groundMesh = nullptr;
    if (!m_options || !m_projectWindow || !m_model)
        return;

    const GS source = resolvedGroundSource();
    m_lastGroundSource = source;

    if (source == GS::Mesh2D) {
        // Ground = 2D mesh vertex elevations, barycentrically interpolated at
        // every path station (same sampler as the 2D mesh profile). Stations
        // off the mesh are skipped, so partial coverage leaves the node row
        // to carry the rest.
        SWMM2DMeshLayer *mesh = firstMeshLayer();
        if (!mesh)
            return;
        forEachPathStationScene([&](double chain, const QPointF &sp) {
            const double z = mesh->sampleZAt(sp.x(), sp.y());
            if (std::isfinite(z))
                m_pathStatic.terrainSamples.push_back(QPointF(chain, z));
        });
        // Vertex-Z edits / remesh / deferred geometry → re-sample.
        m_groundMesh = mesh;
        /**
         * @brief Resample ground after mesh data changes and refresh profile path/track axes. Takes
         * no arguments and returns no value; normal borrowed-layer sampling rules apply.
         */
        auto resample = [this] {
            rebuildTerrainSamples();
            m_plot->setPath(m_pathStatic);
            syncTracksAxes();
        };
        connect(mesh, &SWMM2DMeshLayer::meshEditsChanged, this, resample);
        connect(mesh, &SWMM2DMeshLayer::sceneGeometryReady, this, resample);
        connect(mesh, &SWMM2DMeshLayer::attributeChanged, this,
                [resample](const QString &) { resample(); });
        return;
    }

    if (source != GS::TerrainDEM)
        return; // NodeRims: no samples

    // Live-look up the *current* terrain + vertical factor + canvas SRS
    // from the project window so the ground line always reflects the
    // toolbar's latest selection — even when the user added/changed the
    // terrain after this dialog was opened.
    GISRasterLayer *terrain = m_projectWindow->activeTerrain();
    if (!terrain)
        return;
    const double terrainFactor = m_projectWindow->terrainVertFactor();
    const SpatialReferenceSystem *canvasSRS = m_canvas ? m_canvas->canvasSRS() : nullptr;

    // GISRasterLayer::valueAt expects coords in the *canvas* CRS (it does
    // its own canvas→raster transform internally); forEachPathStationScene
    // delivers canvas-CRS x and NEGATED y, so undo the flip here.
    forEachPathStationScene([&](double chain, const QPointF &sp) {
        bool ok = false;
        const double zRaw = terrain->valueAt(sp.x(), -sp.y(), canvasSRS, /*band=*/1, &ok);
        if (!ok || !std::isfinite(zRaw))
            return; // outside DEM
        // Convert raster vertical unit → model vertical unit so
        // the ground line lines up with the node inverts / rims.
        const double z = zRaw * terrainFactor;
        m_pathStatic.terrainSamples.push_back(QPointF(chain, z));
    });
}

void ProfilePlotDialog::forEachPathStationScene(
    const std::function<void(double, const QPointF &)> &fn) const
{
    if (!m_canvas || !m_model)
        return;
    // The model's cached node / polyline coords live in the *model layer*
    // CRS. Project each station into the canvas CRS when the two differ,
    // otherwise DEM / mesh samples land at the wrong place and the ground
    // line ends up misaligned with the network. The 2D scene is the canvas
    // CRS with Y negated (SWMM2DResultsLayer / SWMM2DMeshLayer convention).
    const SpatialReferenceSystem *canvasSRS = m_canvas->canvasSRS();
    SpatialReferenceSystem *modelSRS = m_model->srs();
    OGRCoordinateTransformation *modelToCanvas = nullptr;
    if (modelSRS && canvasSRS && !modelSRS->equals(*canvasSRS))
        modelToCanvas = modelSRS->createTransformationTo(*canvasSRS);

    forEachPathStation([&](double chain, double mx, double my) {
        double cx = mx, cy = my;
        if (modelToCanvas) {
            double tx = mx, ty = my;
            if (modelToCanvas->Transform(1, &tx, &ty)) {
                cx = tx;
                cy = ty;
            }
        }
        fn(chain, QPointF(cx, -cy));
    });
    if (modelToCanvas)
        OGRCoordinateTransformation::DestroyCT(modelToCanvas);
}

void ProfilePlotDialog::forEachPathStation(
    const std::function<void(double, double, double)> &fn) const
{
    if (!m_model)
        return;
    if (m_routerPath.linkIds.size() + 1 != m_routerPath.nodes.size())
        return;
    if (m_pathStatic.chainage.size() != m_pathStatic.nodes.size())
        return;

    constexpr int kMaxSamplesPerSegment = 20;
    constexpr double kSampleStepHint = 5.0; // model units

    for (int li = 0; li < m_routerPath.linkIds.size(); ++li) {
        const int engLink = m_routerPath.linkIds[li];
        QVector<QPointF> poly = m_model->cachedLinkPolyline(engLink);
        if (poly.isEmpty())
            continue;

        // Orient the polyline along path-traversal direction so chainage
        // accumulates monotonically.  Compare polyline endpoints to the
        // path-upstream node's coord.
        double ux = 0, uy = 0;
        if (m_model->cachedNodeCoord(m_routerPath.nodes[li], &ux, &uy)) {
            const double dStart = std::hypot(poly.first().x() - ux, poly.first().y() - uy);
            const double dEnd = std::hypot(poly.last().x() - ux, poly.last().y() - uy);
            if (dEnd < dStart)
                std::reverse(poly.begin(), poly.end());
        }

        // We need the *path* chainage at each polyline vertex.  Use the
        // segment-length ratio along the polyline scaled to the link's
        // chainage span.
        double polyTotalLen = 0.0;
        QVector<double> cumPoly(poly.size(), 0.0);
        for (int v = 1; v < poly.size(); ++v) {
            const double dx = poly[v].x() - poly[v - 1].x();
            const double dy = poly[v].y() - poly[v - 1].y();
            polyTotalLen += std::hypot(dx, dy);
            cumPoly[v] = polyTotalLen;
        }
        if (polyTotalLen <= 0.0)
            continue;

        const double chainStart = m_pathStatic.chainage[li];
        const double chainEnd = m_pathStatic.chainage[li + 1];
        const double chainSpan = chainEnd - chainStart;

        /**
         * @brief Map geometric distance along a link onto its authored chainage span. Argument
         * `polyDist`: polyline distance in model coordinate units. Returns: linearly scaled real
         * chainage; captured total length is positive and distance is not separately clamped.
         */
        auto chainForPoly = [&](double polyDist) {
            return chainStart + (polyDist / polyTotalLen) * chainSpan;
        };

        for (int v = 0; v + 1 < poly.size(); ++v) {
            const QPointF a = poly[v];
            const QPointF b = poly[v + 1];
            const double segLen = std::hypot(b.x() - a.x(), b.y() - a.y());
            if (segLen <= 0.0)
                continue;
            const int samples =
                std::clamp(static_cast<int>(segLen / kSampleStepHint), 1, kMaxSamplesPerSegment);
            for (int s = 0; s <= samples; ++s) {
                const double t = double(s) / samples;
                const double x = a.x() + t * (b.x() - a.x());
                const double y = a.y() + t * (b.y() - a.y());
                const double pd = cumPoly[v] + t * segLen;
                fn(chainForPoly(pd), x, y);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 2D inundation overlay
// ---------------------------------------------------------------------------

void ProfilePlotDialog::setMapMarkerShown(bool on)
{
    if (m_plot)
        m_plot->setStationCursorEnabled(on);
    bindMapMarker(on && isPlotActive());
}

void ProfilePlotDialog::bindMapMarker(bool on)
{
    if (!on) {
        if (!m_markerOverlay)
            return; // nothing bound (the tool is taken only with the overlay)
        if (m_canvas) {
            if (m_markerTool && m_canvas->activeTool() == m_markerTool)
                m_canvas->setActiveTool(m_markerPrevTool ? m_markerPrevTool.data() : nullptr);
            if (m_markerOverlay)
                m_canvas->removeOverlay(m_markerOverlay.get());
        }
        if (m_markerTool)
            m_markerTool->setOverlay(nullptr);
        m_markerOverlay.reset();
        repaintMapOverlay(QStringLiteral("profile-marker-off"));
        return;
    }
    if (!m_canvas || m_markerOverlay)
        return;
    m_markerOverlay = std::make_unique<MeshProfileOverlay>();
    m_markerOverlay->setDrawLine(false); // the path is the network's; only the marker is ours
    refreshMapMarkerPath();
    m_canvas->addOverlay(m_markerOverlay.get());
    if (!m_markerTool) {
        m_markerTool = new MapToolProfileMarker(m_canvas, this);
        // Map or 3D drag -> station cursor (display-only: no echo).
        connect(m_markerTool, &MapToolProfileMarker::markerChainageChanged, this,
                [this](double chainage) {
                    const double real = realForMarkerChainage(chainage);
                    m_plot->setStationCursor(real);
                    placeMapMarker(real);
                    if (m_binding)
                        m_binding->captureChanged(); // a saved profile keeps the station
                });
    }
    m_markerTool->setOverlay(m_markerOverlay.get());
    if (m_canvas->activeTool() != m_markerTool) {
        m_markerPrevTool = m_canvas->activeTool();
        m_canvas->setActiveTool(m_markerTool);
    }
    placeMapMarker(m_plot->stationCursor());
}

void ProfilePlotDialog::refreshMapMarkerPath()
{
    m_markerStations.clear();
    if (!m_markerOverlay)
        return;
    QVector<QPointF> scene;
    double along = 0.0;
    forEachPathStationScene([&](double chain, const QPointF &pt) {
        if (!scene.isEmpty())
            along += std::hypot(pt.x() - scene.back().x(), pt.y() - scene.back().y());
        if (!m_markerStations.isEmpty() && chain < m_markerStations.back().x())
            chain = m_markerStations.back().x(); // keep the table increasing
        scene.append(pt);
        m_markerStations.append(QPointF(chain, along));
    });
    m_markerOverlay->setPolyline(scene);
    if (m_plot)
        placeMapMarker(m_plot->stationCursor());
}

double ProfilePlotDialog::markerChainageForReal(double real) const
{
    if (m_markerStations.isEmpty())
        return -1.0;
    if (real <= m_markerStations.first().x())
        return m_markerStations.first().y();
    for (int i = 1; i < m_markerStations.size(); ++i) {
        const QPointF a = m_markerStations[i - 1], b = m_markerStations[i];
        if (real > b.x())
            continue;
        const double span = b.x() - a.x();
        return span > 0.0 ? a.y() + (real - a.x()) / span * (b.y() - a.y()) : a.y();
    }
    return m_markerStations.last().y();
}

double ProfilePlotDialog::realForMarkerChainage(double chainage) const
{
    if (m_markerStations.isEmpty())
        return 0.0;
    if (chainage <= m_markerStations.first().y())
        return m_markerStations.first().x();
    for (int i = 1; i < m_markerStations.size(); ++i) {
        const QPointF a = m_markerStations[i - 1], b = m_markerStations[i];
        if (chainage > b.y())
            continue;
        const double span = b.y() - a.y();
        return span > 0.0 ? a.x() + (chainage - a.y()) / span * (b.x() - a.x()) : a.x();
    }
    return m_markerStations.last().x();
}

void ProfilePlotDialog::placeMapMarker(double real)
{
    if (!m_markerOverlay || real < 0.0)
        return;
    m_markerOverlay->setArrowChainage(markerChainageForReal(real));
    // The distance as the plot's axis gives it, in the project's length unit.
    const double length = m_pathStatic.chainage.size() >= 2
                              ? m_pathStatic.chainage.last() - m_pathStatic.chainage.first()
                              : 0.0;
    auto *us = m_projectWindow ? m_projectWindow->unitSystem() : UnitSystem::instance();
    const QString unit = us ? us->lengthLabel() : QString();
    const QString number = QLocale().toString(real, 'f', length < 100.0 ? 1 : 0);
    m_markerOverlay->setMarkerLabel(unit.isEmpty() ? number : number + QLatin1Char(' ') + unit);
    m_markerOverlay->setMarkerWaterTable(markerWaterTableMetres(real));
    repaintMapOverlay(QStringLiteral("profile-marker"));
}

void ProfilePlotDialog::repaintMapOverlay(const QString &reason)
{
    // Through the 3D view when the project has one: it repaints its overlay and the map.
    IMapSurface *surface = m_projectWindow ? m_projectWindow->globeView() : nullptr;
    if (!surface)
        surface = m_canvas.data();
    if (surface)
        surface->invalidate(IMapSurface::Overlay, reason);
}

void ProfilePlotDialog::rebuildGroundwaterStations()
{
    disconnect(m_gwTimeConnection);
    disconnect(m_gwRowConnection);
    disconnect(m_gwLateConnection);
    m_gwLayer = nullptr;
    m_gwChainage.clear();
    m_gwCells.clear();
    m_gwBreaks.clear();
    SWMM2DResultsLayer *results =
        m_projectWindow && m_model && m_canvas ? m_projectWindow->active2DResultsLayer() : nullptr;
    m_gwGeneration = results && results->source() ? results->source()->resultGeneration() : -1;
    if (results) {
        // A live run publishes groundwater after its tick's depths are shown, and its first
        // payload after a profile that was already open: look again when the results moved
        // without a frame change.
        m_gwLateConnection =
            connect(results, &SWMM2DResultsLayer::repaintRequested, this, [this, results] {
                IMesh2DSource *source = results->source();
                const int generation = source ? source->resultGeneration() : -1;
                if (generation == m_gwGeneration)
                    return;
                m_gwGeneration = generation;
                if (m_gwLayer)
                    refreshGroundwater();
                else if (openswmmvis::results::SigmaColumnModel(source).hasGroundwater())
                    rebuildGroundwaterStations();
            });
    }
    if (results && results->source() &&
        openswmmvis::results::SigmaColumnModel(results->source()).hasGroundwater()) {
        // The path in the results' scene, its geometric chainage mapped back to link lengths.
        QVector<QPointF> scenePath;
        QVector<double> sceneChain, realChain;
        forEachPathStationScene([&](double chain, const QPointF &sp) {
            const double length = scenePath.isEmpty() ? 0.0 : QLineF(scenePath.last(), sp).length();
            if (!scenePath.isEmpty() && length == 0.0)
                return;
            sceneChain.push_back(sceneChain.isEmpty() ? 0.0 : sceneChain.last() + length);
            realChain.push_back(chain);
            scenePath.push_back(sp);
        });
        const auto section =
            MeshProfileSampler::buildMeshProfile(nullptr, results, scenePath, 0.0, false);
        int interval = 1;
        for (const auto &sample : section.samples) {
            while (interval + 1 < sceneChain.size() && sample.chainage > sceneChain[interval])
                ++interval;
            if (interval >= sceneChain.size())
                break;
            const double span = sceneChain[interval] - sceneChain[interval - 1];
            const double fraction = span > 0.0 ? (sample.chainage - sceneChain[interval - 1]) / span : 0.0;
            m_gwChainage.push_back(realChain[interval - 1] +
                                   fraction * (realChain[interval] - realChain[interval - 1]));
            m_gwCells.push_back(sample.triIdx);
            m_gwBreaks.push_back(sample.breakBefore);
        }
        m_gwLayer = results;
        m_gwTimeConnection = connect(results, &SWMM2DResultsLayer::currentTimeChanged, this,
                                     [this](int) { refreshGroundwater(); });
        // The marker's drop follows the 3D table row.
        m_gwRowConnection = connect(results->groundwaterTableSublayer(),
                                    &OpenSWMM::Render::ISublayer::invalidated, this, [this] {
                                        if (m_markerOverlay)
                                            placeMapMarker(m_plot->stationCursor());
                                    });
    }
    m_hasGroundwater = m_gwLayer != nullptr; // the Display panel offers the groundwater rows
    refreshDisplayRows();
    refreshGroundwater();
}

void ProfilePlotDialog::refreshGroundwater()
{
    m_gwStations.clear();
    if (m_gwLayer && m_gwLayer->source())
        m_gwGeneration = m_gwLayer->source()->resultGeneration();
    if (m_gwLayer && m_gwLayer->source() && !m_gwCells.isEmpty()) {
        openswmmvis::results::SigmaColumnModel model(m_gwLayer->source());
        // The profile's elevations are in the model's units.
        int units = 0;
        if (m_model && m_model->engine())
            swmm_get_flow_units(m_model->engine(), &units);
        model.setElevationUnits(units >= 3 ? QStringLiteral("m") : QStringLiteral("ft"));
        // The aquifer's water contents come from the mesh layer the results belong to.
        QPointer<SWMM2DMeshLayer> mesh;
        if (m_canvas)
            for (OpenSWMMVisLayer *layer : m_canvas->layers())
                if (auto *m = qobject_cast<SWMM2DMeshLayer *>(layer)) {
                    mesh = m;
                    break;
                }
        model.setParameters([mesh](int cell, double &thetaS, double &thetaR) {
            if (!mesh)
                return false;
            thetaS = mesh->groundwaterCellValue(cell, QByteArrayLiteral("gw.thetaS"));
            thetaR = mesh->groundwaterCellValue(cell, QByteArrayLiteral("gw.thetaR"));
            return std::isfinite(thetaS) && std::isfinite(thetaR);
        });
        QVector<openswmmvis::results::SigmaColumn> columns;
        auto *source = m_gwLayer->source();
        if (model.read(m_gwCells, source->simTimeAt(m_gwLayer->currentTimeIndex()), columns)) {
            m_gwStations.reserve(columns.size());
            for (int i = 0; i < columns.size(); ++i) {
                GroundwaterSection::Station station;
                station.chainage = m_gwChainage[i];
                station.breakBefore = m_gwBreaks[i];
                station.column = columns[i];
                station.cell = m_gwCells[i];
                m_gwStations.append(station);
            }
        }
    }
    m_plot->setGroundwater(m_gwStations);
    if (m_markerOverlay)
        placeMapMarker(m_plot->stationCursor());
}

double ProfilePlotDialog::markerWaterTableMetres(double real) const
{
    // The marker drops to the table while the 3D view shows it (and the profiles do).
    const auto *row = m_gwLayer ? m_gwLayer->groundwaterTableSublayer() : nullptr;
    if (!m_gwStyle->showTable() || !row || !row->isVisible())
        return std::numeric_limits<double>::quiet_NaN();
    const double table = GroundwaterSection::tableAt(m_plot->drawnGroundwater(), real);
    int units = 0;
    if (m_model && m_model->engine())
        swmm_get_flow_units(m_model->engine(), &units);
    return units >= 3 ? table : table * 0.3048;
}

void ProfilePlotDialog::rebuildSurface2DStations()
{
    refreshMapMarkerPath(); // the path moved: so does the marker's
    m_surface2D.clear();
    m_surface2DMaxApplied = false;
    if (m_surface2DLayer)
        disconnect(m_surface2DLayer.data(), nullptr, this, nullptr);
    m_surface2DLayer = nullptr;
    rebuildGroundwaterStations(); // after the disconnect above, which may have cut ours

    /**
     * @brief Clear displayed 2D surface samples. Takes no arguments and returns no value; cached
     * bindings are handled by the enclosing rebuild.
     */
    auto clearPlot = [this] { m_plot->setSurface2DSamples({}); };
    if (!m_options || !(m_options->show2DInundation() || m_options->showMax2DInundation())) {
        clearPlot();
        return;
    }
    if (!m_projectWindow || !m_model || !m_canvas) {
        clearPlot();
        return;
    }

    SWMM2DResultsLayer *results = m_projectWindow->active2DResultsLayer();
    if (!results || !results->source()) {
        clearPlot();
        return;
    }

    // Resolve every storage-triangle crossing, retaining signed surfaces at
    // dry corners of wet cells. A regular station grid misses the shoreline.
    // Use the results bed: adding depth to an unrelated mesh/DEM moves WSE.
    QVector<QPointF> scenePath;
    QVector<double> sceneChain, realChain;
    forEachPathStationScene([&](double chain, const QPointF &sp) {
        const double length = scenePath.isEmpty() ? 0.0 : QLineF(scenePath.last(), sp).length();
        if (!scenePath.isEmpty() && length == 0.0)
            return;
        sceneChain.push_back(sceneChain.isEmpty() ? 0.0 : sceneChain.last() + length);
        realChain.push_back(chain);
        scenePath.push_back(sp);
    });
    // Sample once, then map geometric distance back to authored link length.
    // This also avoids recomputing/copying the maximum field per path segment.
    const auto section =
        MeshProfileSampler::buildMeshProfile(nullptr, results, scenePath, 0.0, false);
    int interval = 1;
    for (const auto &sample : section.samples) {
        while (interval + 1 < sceneChain.size() && sample.chainage > sceneChain[interval])
            ++interval;
        if (interval >= sceneChain.size())
            break;
        const double fraction = (sample.chainage - sceneChain[interval - 1]) /
                                (sceneChain[interval] - sceneChain[interval - 1]);
        Surface2DStation st;
        st.chainage =
            realChain[interval - 1] + fraction * (realChain[interval] - realChain[interval - 1]);
        st.scenePt = sample.scenePt;
        st.displayTriIdx = sample.displayTriIdx;
        st.boundaryTriIdx = sample.boundaryTriIdx;
        st.bed = sample.ground;
        st.breakBefore = sample.breakBefore;
        m_surface2D.push_back(st);
    }
    m_surface2DGeometryRevision = results->geomRevision();

    m_surface2DLayer = results;
    connect(results, &SWMM2DResultsLayer::waterDisplayPolicyChanged, this,
            &ProfilePlotDialog::refreshSurface2DDepths);
    // Frame changes (canvas animation of a visible layer, or our own
    // setCurrentSimTimeAsOf from onAnimationTimeChanged) → re-read depths.
    connect(results, &SWMM2DResultsLayer::currentTimeChanged, this, [this](int) {
        if (m_surface2D.isEmpty())
            rebuildSurface2DStations();
        else
            refreshSurface2DDepths();
    });
    // The temporal maximum is fitted by the layer (on its worker when async);
    // new frames can only raise it, so ask again whenever they arrive.
    connect(results, &SWMM2DResultsLayer::envelopeReady, this,
            &ProfilePlotDialog::applySurface2DEnvelope);
    connect(results, &SWMM2DResultsLayer::timeRangeChanged, this,
            &ProfilePlotDialog::requestSurface2DEnvelope);
    connect(results, &QObject::destroyed, this, [this] {
        m_surface2D.clear();
        m_surface2DLayer = nullptr;
        m_plot->setSurface2DSamples({});
    });
    refreshSurface2DDepths();
    requestSurface2DEnvelope();
}

void ProfilePlotDialog::requestSurface2DEnvelope()
{
    m_surface2DMaxApplied = false;
    if (!m_options || !m_options->showMax2DInundation() || !m_surface2DLayer ||
        m_surface2D.isEmpty())
        return;
    if (m_surface2DGeometryRevision != m_surface2DLayer->geomRevision()) {
        rebuildSurface2DStations(); // requests again on the new stations
        return;
    }
    // Complete already (always so without the worker): sample it now.
    // Otherwise the layer fits the missing frames and envelopeReady applies it.
    if (m_surface2DLayer->envelopeComplete())
        applySurface2DEnvelope();
    else
        m_surface2DLayer->requestEnvelope();
}

void ProfilePlotDialog::applySurface2DEnvelope()
{
    if (!m_options || !m_options->showMax2DInundation() || !m_surface2DLayer ||
        m_surface2D.isEmpty() || m_surface2DGeometryRevision != m_surface2DLayer->geomRevision())
        return;
    const auto maxima = m_surface2DLayer->maxSurfaceDepths();
    for (Surface2DStation &st : m_surface2D)
        st.signedMaxDepth =
            maxima.empty() || st.displayTriIdx < 0
                ? std::numeric_limits<double>::quiet_NaN()
                : MeshProfileSampler::signedMaxWaterDepth(m_surface2DLayer, st.displayTriIdx,
                                                          st.boundaryTriIdx, st.scenePt, maxima);
    m_surface2DMaxApplied = true;
    refreshSurface2DDepths();
}

void ProfilePlotDialog::refreshSurface2DDepths()
{
    if (m_surface2DLayer && m_surface2DGeometryRevision != m_surface2DLayer->geomRevision()) {
        rebuildSurface2DStations();
        return;
    }
    QVector<ProfilePlotWidget::Surface2DSample> out;
    if (m_surface2DLayer && !m_surface2D.isEmpty()) {
        out.reserve(m_surface2D.size());
        const double scale = m_surface2DLayer->depthToMeshUnits();
        for (const Surface2DStation &st : m_surface2D) {
            ProfilePlotWidget::Surface2DSample s;
            s.chainage = st.chainage;
            s.bed = st.bed;
            s.breakBefore = st.breakBefore;
            s.wse = st.bed +
                    scale * MeshProfileSampler::signedWaterDepth(m_surface2DLayer, st.displayTriIdx,
                                                                 st.boundaryTriIdx, st.scenePt);
            s.maxWse = st.bed + scale * st.signedMaxDepth;
            out.push_back(s);
        }
    }
    m_plot->setSurface2DSamples(out);
}

void ProfilePlotDialog::refreshLidWaterStates()
{
    if (!m_plot || !m_actLidWater || !m_actLidHead)
        return;
    QStringList names;
    for (const auto &node : m_pathStatic.nodes)
        if (!node.lidLayers.isEmpty())
            names.append(node.name);
    m_actLidWater->setVisible(!names.isEmpty());
    m_actLidHead->setVisible(!names.isEmpty());
    openswmmvis::io::LidStateFrame frame;
    auto *primary = m_anim ? m_anim->primaryLayer() : nullptr;
    const bool enabled = m_actLidWater->isChecked() || m_actLidHead->isChecked();
    if (!names.isEmpty() && enabled && primary) {
        // Respect source visibility: do not silently show another run's LID
        // states when the primary source has been unchecked.
        bool selected = true;
        for (auto it = m_actionLayer.cbegin(); it != m_actionLayer.cend(); ++it)
            if (it.value() == primary)
                selected = it.key()->isChecked();
        if (selected) {
            frame = primary->lidStateAt(primary->currentDateTime(), names);
            int units = 0;
            if (m_model && m_model->engine())
                swmm_get_flow_units(m_model->engine(), &units);
            const bool si = units >= 3;
            const double scale = frame.si == si ? 1.0 : si ? .3048 : 1.0 / .3048;
            for (auto &node : frame.nodes)
                for (auto &cell : node.cells) {
                    cell.bottom *= scale;
                    cell.top *= scale;
                    cell.pressure *= scale;
                    cell.head *= scale;
                }
            frame.si = si;
        } else
            frame.status = tr("Primary results source is hidden.");
    } else if (!primary)
        frame.status = tr("Open results or run the model to view LID water states.");
    m_plot->setLidWaterState(frame, m_actLidWater->isChecked(), m_actLidHead->isChecked());
}

void ProfilePlotDialog::onAnimationTimeChanged(const QDateTime &dt)
{
    if (!m_anim)
        return;
    auto *primary = m_anim->primaryLayer();
    if (!primary)
        return;
    const int period = primary->periodIndexForDateTime(dt);
    m_plot->setCurrentPeriod(/*sourceIdx=*/0, period);
    m_plot->setCurrentDateTime(dt);
    refreshLidWaterStates();
    if (m_tracks)
        m_tracks->setCurrentPeriod(period);
    // Advance the 2D layer ourselves: the canvas only steps VISIBLE 2D
    // layers, so a hidden layer's overlay would otherwise freeze. No-op
    // when already on that frame; currentTimeChanged → refreshSurface2DDepths.
    // A minimized dialog does not drive it; showEvent catches up on restore.
    if (m_surface2DLayer && isPlotActive())
        m_surface2DLayer->setCurrentSimTimeAsOf(dt);
}

// ---------------------------------------------------------------------------
// Attribute tracks (synced pane below the profile)
// ---------------------------------------------------------------------------

void ProfilePlotDialog::buildAttributeTracksUi()
{
    using openswmmvis::plot::PlotAttribute;
    using openswmmvis::plot::labelFor;

    // ── "Add track ▾" attribute picker + master show/hide toggle, at the Display panel's
    //    foot (P4) ──
    m_tracksButton = new QToolButton(this);
    m_tracksButton->setObjectName(QStringLiteral("addTrack"));
    m_tracksButton->setText(tr("Add track"));
    m_tracksButton->setIcon(
        openswmmvis::ui::IconFactory::icon(QStringLiteral("AttributeTracks")));
    m_tracksButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_tracksButton->setPopupMode(QToolButton::InstantPopup);
    m_tracksButton->setAutoRaise(true);
    m_tracksButton->setToolTip(tr("Attribute Tracks — add profile charts of node/link attributes "
                                  "below the plot, x-axis synced to the profile"));
    m_tracksMenu = new QMenu(m_tracksButton);
    m_tracksButton->setMenu(m_tracksMenu);

    // Checkable menu entries — one per trackable attribute, grouped.
    // QAction::setData carries the enum so one handler serves all.
    // (Species entries carry a QString token instead — see
    // refreshTracksMenuSpecies; the data's variant TYPE tells them apart.)
    /**
     * @brief Add fixed-attribute track checkboxes under a menu section. Argument `sectionTitle`:
     * translated section label. Argument `attrs`: borrowed enum list copied into action
     * callbacks/data. Returns: menu-owned section action; toggles write shared options.
     */
    auto addAttrActions = [this](const QString &sectionTitle, const QVector<PlotAttribute> &attrs) {
        QAction *section = m_tracksMenu->addSection(sectionTitle);
        for (PlotAttribute a : attrs) {
            QAction *act = m_tracksMenu->addAction(labelFor(a));
            act->setCheckable(true);
            act->setChecked(m_trackOptions->isAttributeVisible(a));
            act->setData(int(a));
            connect(act, &QAction::toggled, this, [this, a](bool on) {
                // Options object is the single source of truth; its
                // changed() drives the rebuild and menu re-sync.
                m_trackOptions->setAttributeVisible(a, on);
            });
        }
        return section;
    };
    addAttrActions(tr("Node attributes"), openswmmvis::plot::nodePlotAttributes());
    m_tracksLinkSection =
        addAttrActions(tr("Link attributes"), openswmmvis::plot::linkPlotAttributes());
    refreshTracksMenuSpecies();

    // Master show/hide toggle. Named ⇒ its checked state persists via the
    // DialogLayoutWatcher toggle group, like ComparisonPlotDialog's panel
    // toggles.
    m_actShowTracks =
        new QAction(openswmmvis::ui::IconFactory::icon(QStringLiteral("AttributeTracks")),
                    tr("Show tracks"), this);
    m_actShowTracks->setObjectName(QStringLiteral("showAttributeTracks"));
    m_actShowTracks->setCheckable(true);
    m_actShowTracks->setChecked(true);
    connect(m_actShowTracks, &QAction::toggled, this, [this](bool on) {
        if (!on && m_profileSplit && m_tracksScroll && m_tracksScroll->isVisible()) {
            // Remember the expanded proportions for the re-show.
            const QList<int> sizes = m_profileSplit->sizes();
            if (sizes.size() == 2 && sizes[1] >= kTracksPaneMinHeightPx)
                m_lastSplitSizes = sizes;
        }
        updateTracksPaneVisibility(); // re-show also re-expands the pane
    });

    // Remember the user's split so a hide/re-show round-trips it.
    connect(m_profileSplit, &QSplitter::splitterMoved, this, [this]() {
        if (!m_tracksScroll || !m_tracksScroll->isVisible())
            return;
        const QList<int> sizes = m_profileSplit->sizes();
        if (sizes.size() == 2 && sizes[1] >= kTracksPaneMinHeightPx)
            m_lastSplitSizes = sizes;
    });

    // The plot's left gutter widens with its y tick labels; the tracks follow it.
    connect(m_plot, &ProfilePlotWidget::leftMarginChanged, this, [this](int px) {
        m_tracks->setHorizontalMargins(px, m_plot->rightMargin());
    });
    connect(m_plot, &ProfilePlotWidget::rightMarginChanged, this, [this](int px) {
        m_tracks->setHorizontalMargins(m_plot->leftMargin(), px);
    });

    // ── X-axis sync, both directions, one re-entrancy guard ────────────
    connect(m_plot, &ProfilePlotWidget::visibleXRangeChanged, this,
            [this](double vxMin, double vxMax) {
                if (m_syncingX)
                    return;
                m_syncingX = true;
                m_tracks->setVisibleXRange(vxMin, vxMax);
                m_syncingX = false;
            });
    connect(m_tracks, &ProfileAttributeTracksWidget::visibleXRangeChanged, this,
            [this](double vxMin, double vxMax) {
                if (m_syncingX)
                    return;
                m_syncingX = true;
                m_plot->setVisibleXRange(vxMin, vxMax);
                m_syncingX = false;
            });

    // ── Options changed → persist, re-sync menu checks, rebuild ────────
    connect(m_trackOptions, &ProfileAttributeTrackOptions::changed, this, [this]() {
        QSettings s;
        s.beginGroup(QLatin1String(kTrackSettingsGroup));
        m_trackOptions->writeTo(s);
        s.endGroup();
        // Menu checks follow the options object (the Display Options tree
        // edits the same instance) — block the actions' toggled() so this
        // re-sync can't loop back into setAttributeVisible.
        if (m_tracksMenu) {
            const auto acts = m_tracksMenu->actions();
            for (QAction *act : acts) {
                if (!act->isCheckable() || !act->data().isValid())
                    continue;
                QSignalBlocker block(act);
                // Species entries carry the scope-qualified token as a
                // QString; fixed attributes carry the enum as an int.
                if (act->data().typeId() == QMetaType::QString) {
                    const QString token = act->data().toString();
                    const bool nodeScope = token.endsWith(QLatin1String("@node"));
                    act->setChecked(m_trackOptions->isSpeciesTrackVisible(
                        token.left(token.size() - 5), nodeScope));
                } else {
                    const auto a = PlotAttribute(act->data().toInt());
                    act->setChecked(m_trackOptions->isAttributeVisible(a));
                }
            }
        }
        rebuildTracks();
    });

    syncTracksAxes();
    updateTracksPaneVisibility();
    // Initial data load happens through rebindSources() → rebuildTracks().
}

void ProfilePlotDialog::refreshTracksMenuSpecies()
{
    // Y2b-2 follow-up (amendment D-Y4): one checkable entry per species ×
    // scope, sitting with its scope's fixed attributes. The offered set is
    // the union across the current source layers — a species only one
    // overlay run carries is still trackable (the other sources render an
    // empty row for it, same as any element they don't know).
    if (!m_tracksMenu || !m_trackOptions)
        return;

    for (QAction *act : std::as_const(m_speciesTrackActions)) {
        m_tracksMenu->removeAction(act);
        delete act;
    }
    m_speciesTrackActions.clear();

    QStringList species;
    const QList<SWMMResultsLayer *> layers = openswmmvis::ui::profileResultSources(
        m_anim.data(), m_projectWindow.data(), m_canvas.data());
    for (SWMMResultsLayer *l : layers) {
        if (!l)
            continue;
        for (const QString &sp : l->speciesNames())
            if (!sp.isEmpty() && !species.contains(sp))
                species.append(sp);
    }
    if (species.isEmpty())
        return;

    /**
     * @brief Create a scope-qualified species track action. Argument `sp`: copied species name.
     * Argument `nodeScope`: true for nodes, false links. Argument `before`: nullable menu action
     * insertion anchor, null appends. Returns: no value; menu owns the new action, stored in the
     * replacement list, and toggles update shared options.
     */
    auto addSpeciesAction = [this](const QString &sp, bool nodeScope, QAction *before) {
        const auto d = openswmmvis::plot::ResultDescriptor::forSpecies(sp);
        auto *act = new QAction(d.label(), m_tracksMenu);
        act->setCheckable(true);
        act->setChecked(m_trackOptions->isSpeciesTrackVisible(sp, nodeScope));
        act->setData(sp + (nodeScope ? QLatin1String("@node") : QLatin1String("@link")));
        connect(act, &QAction::toggled, this, [this, sp, nodeScope](bool on) {
            m_trackOptions->setSpeciesTrackVisible(sp, nodeScope, on);
        });
        if (before)
            m_tracksMenu->insertAction(before, act);
        else
            m_tracksMenu->addAction(act);
        m_speciesTrackActions.push_back(act);
    };
    for (const QString &sp : std::as_const(species))
        addSpeciesAction(sp, /*nodeScope=*/true, m_tracksLinkSection);
    for (const QString &sp : std::as_const(species))
        addSpeciesAction(sp, /*nodeScope=*/false, nullptr);
}

void ProfilePlotDialog::updateTracksPaneVisibility()
{
    if (!m_tracksScroll || !m_profileSplit)
        return;
    const bool any = m_trackOptions && m_trackOptions->anyAttributeVisible();
    const bool show = any && (!m_actShowTracks || m_actShowTracks->isChecked());
    if (m_actShowTracks)
        m_actShowTracks->setEnabled(any);
    // Hiding the pane also hides the splitter handle — with no attribute
    // selected the dialog looks exactly as it did before this feature.
    m_tracksScroll->setVisible(show);
    if (show)
        ensureTracksPaneExpanded();
    syncTracksGutter(); // hidden pane ⇒ give the plot its full width back
}

void ProfilePlotDialog::ensureTracksPaneExpanded()
{
    if (!m_profileSplit || !m_tracksScroll)
        return;
    QList<int> sizes = m_profileSplit->sizes();
    if (sizes.size() != 2)
        return;
    // A zero / sliver pane is what a persisted collapsed split (older
    // sessions could drag it to zero) or a fresh show() leaves behind, and
    // it reads as "the tracks never appeared". Restore the last good split,
    // else fall back to the 3:1 default.
    if (sizes[1] >= kTracksPaneMinHeightPx)
        return;
    if (m_lastSplitSizes.size() == 2 && m_lastSplitSizes[1] >= kTracksPaneMinHeightPx) {
        m_profileSplit->setSizes(m_lastSplitSizes);
        return;
    }
    const int total = std::max(sizes[0] + sizes[1], 4 * kTracksPaneMinHeightPx);
    const int tracks = std::max(kTracksPaneMinHeightPx, total / 4);
    m_profileSplit->setSizes({total - tracks, tracks});
}

void ProfilePlotDialog::showEvent(QShowEvent *event)
{
    openswmmvis::ui::PlotPanelView::showEvent(event);
    if (m_surface2DLayer && m_anim)
        m_surface2DLayer->setCurrentSimTimeAsOf(m_anim->currentDateTime());
    // DialogLayoutWatcher restores the named splitter's state synchronously
    // during this same Show — possibly a zero-height tracks pane persisted
    // by an older session that could still drag-collapse it. The toggle is
    // the source of truth: if it says shown, make sure the pane actually
    // has height once the restore has settled.
    QTimer::singleShot(0, this, [this]() {
        if (!m_tracksScroll || !m_tracksScroll->isVisible())
            return;
        ensureTracksPaneExpanded();
    });
}

bool ProfilePlotDialog::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_tracks && event->type() == QEvent::Resize)
        syncTracksGutter();
    return openswmmvis::ui::PlotPanelView::eventFilter(watched, event);
}

void ProfilePlotDialog::syncTracksGutter()
{
    if (!m_plotHolder || !m_tracksScroll)
        return;
    // How much narrower the tracks widget is than the pane it sits in — the
    // vertical scrollbar, or 0 where the style draws it as an overlay. With
    // the pane hidden there is nothing to line up with, and the plot must get
    // the full width back (§3.1: no attribute selected ⇒ dialog looks exactly
    // as it did before this feature).
    const int deficit =
        m_tracksScroll->isVisible()
            ? std::max(0, m_tracksScroll->width() - m_tracksScroll->viewport()->width())
            : 0;
    auto *lay = m_plotHolder->layout();
    if (!lay)
        return;
    const QMargins m = lay->contentsMargins();
    if (m.right() == deficit)
        return;
    lay->setContentsMargins(m.left(), m.top(), deficit, m.bottom());
}

void ProfilePlotDialog::syncTracksAxes()
{
    if (!m_tracks || !m_plot)
        return;
    syncTracksGutter();
    m_tracks->setVirtualChainage(m_plot->virtualChainageTable());
    m_tracks->setHorizontalMargins(m_plot->leftMargin(), m_plot->rightMargin());
    m_tracks->setRealChainageMapper([plot = QPointer<ProfilePlotWidget>(m_plot)](double vx) {
        return plot ? plot->virtualToRealChainage(vx) : vx;
    });
    const QRectF r = m_plot->visibleDataRange();
    m_tracks->setVisibleXRange(r.left(), r.right());

    auto *us = m_projectWindow ? m_projectWindow->unitSystem() : UnitSystem::instance();
    const QString unit = us ? us->lengthLabel() : QString();
    m_tracks->setXLabel(unit.isEmpty() ? tr("Distance") : tr("Distance (%1)").arg(unit));
}

void ProfilePlotDialog::rebuildTracks()
{
    using openswmmvis::plot::PlotAttribute;
    if (!m_tracks || !m_trackOptions)
        return;

    updateTracksPaneVisibility();

    const QVector<PlotAttribute> attrs = m_trackOptions->visibleAttributes();
    const QVector<QPair<QString, bool>> speciesTracks = m_trackOptions->visibleSpeciesTracks();
    if ((attrs.isEmpty() && speciesTracks.isEmpty()) || !m_sourceMenu) {
        m_trackRowIds.clear();
        m_tracks->setTracks({});
        return;
    }

    // ── Collect checked sources (GUI thread — safe QObject reads) ──────
    struct TrackJob {
        QString sourceId;
        QColor color;
        bool primary = false;
        QPointer<SWMMResultsLayer> layer; ///< GUI thread only
        // The worker uses only these: a raw cache key it never dereferences and
        // what the fetch needs from the layer, captured here on the GUI thread.
        SWMMResultsLayer *key = nullptr;
        ProfileSourceFetcher::FetchPlan plan;
    };
    QVector<TrackJob> jobs;
    SWMMResultsLayer *primaryLayer = m_anim ? m_anim->primaryLayer() : nullptr;
    const auto actions = m_sourceMenu->actions();
    for (QAction *act : actions) {
        if (!act || !act->isChecked())
            continue;
        QPointer<SWMMResultsLayer> layer = m_actionLayer.value(act);
        if (!layer)
            continue;
        TrackJob j;
        j.sourceId = layer->scenarioName().isEmpty()
                         ? QFileInfo(layer->resultsFilePath()).completeBaseName()
                         : layer->scenarioName();
        j.color = layer->profileLineColor();
        j.primary = (layer.data() == primaryLayer);
        j.layer = layer;
        j.key = layer.data();
        j.plan = ProfileSourceFetcher::plan(layer, m_pathStatic);
        jobs.push_back(j);
    }
    if (jobs.isEmpty()) {
        m_trackRowIds.clear();
        m_tracks->setTracks({});
        return;
    }
    // Envelopes are drawn for the primary source; if the animation primary
    // isn't among the checked sources, promote the first so the band still
    // has an owner.
    if (std::none_of(jobs.cbegin(), jobs.cend(), [](const TrackJob &j) { return j.primary; }))
        jobs[0].primary = true;

    // ── Resolve titles/pens on the GUI thread ──────────────────────────
    namespace P = openswmmvis::plot;
    P::UnitSystem us = P::UnitSystem::US;
    if (primaryLayer)
        us = P::unitSystemFromFlowUnits(primaryLayer->flowUnits());
    struct TrackSpec {
        PlotAttribute attr = PlotAttribute::Unknown;
        QString species; ///< empty = fixed attribute track
        bool isNode = true;
        QString title;
        QPen pen;
        QString cacheKey;
        QString rowId; ///< its Display panel row (P4)
    };
    QVector<TrackSpec> specs;
    specs.reserve(attrs.size() + speciesTracks.size());
    for (PlotAttribute a : attrs) {
        TrackSpec spec;
        spec.attr = a;
        spec.isNode = ProfileAttributeSampler::isNodeAttribute(a);
        spec.title = P::labelWithUnits(a, us);
        spec.pen = m_trackOptions->penFor(a);
        spec.cacheKey = QStringLiteral("a:%1").arg(int(a));
        spec.rowId = ProfileDisplayRows::trackId(a);
        specs.push_back(spec);
    }
    // Species tracks (Y2b-2 follow-up) — name-keyed; a visible species no
    // checked source carries (e.g. persisted from another model) is
    // skipped rather than rendered as a permanently-empty track.
    for (const auto &st : speciesTracks) {
        const bool known = std::any_of(jobs.cbegin(), jobs.cend(), [&st](const TrackJob &j) {
            return j.layer && j.layer->speciesNames().contains(st.first);
        });
        if (!known)
            continue;
        const auto d = P::ResultDescriptor::forSpecies(st.first);
        // V0: the units the run states for this species (ug/L, count/L, …).
        QString speciesUnits = d.unitLabel(us);
        for (const TrackJob &j : jobs) {
            if (!j.layer)
                continue;
            const auto catalog = j.layer->speciesCatalog();
            if (const auto *entry = catalog.find(st.first); entry && entry->unitsKnown) {
                speciesUnits = entry->units;
                break;
            }
        }
        TrackSpec spec;
        spec.species = st.first;
        spec.isNode = st.second;
        spec.title = tr("%1 (%2) — %3")
                         .arg(d.label(), speciesUnits, st.second ? tr("nodes") : tr("links"));
        spec.pen = m_trackOptions->speciesTrackPenFor(st.first, st.second);
        spec.cacheKey = st.first + (st.second ? QLatin1String("@node") : QLatin1String("@link"));
        spec.rowId = ProfileDisplayRows::trackId(st.first, st.second);
        specs.push_back(spec);
    }
    if (specs.isEmpty()) {
        m_trackRowIds.clear();
        m_tracks->setTracks({});
        return;
    }

    // ── Fetch off-thread; cookie guards stale returns (rebindSources
    // pattern). Cache snapshot shares refcounted profiles with the worker.
    const int cookie = ++m_trackLoadCookie;
    const auto pathSnapshot = m_pathStatic;
    const auto cacheSnapshot = m_attrCache;

    using TW = ProfileAttributeTracksWidget;
    struct TracksResult {
        QVector<TW::Track> tracks;
        QStringList rowIds; ///< per track, its Display panel row
        QHash<QPair<SWMMResultsLayer *, QString>,
              std::shared_ptr<const ProfileAttributeSampler::AttributeProfile>>
            fresh;
    };

    auto future = QtConcurrent::run([jobs, specs, pathSnapshot, cacheSnapshot]() -> TracksResult {
        TracksResult res;
        res.tracks.reserve(specs.size());
        for (const TrackSpec &spec : specs) {
            TW::Track t;
            t.attribute = spec.attr;
            t.isNodeAttribute = spec.isNode;
            t.title = spec.title;
            t.pen = spec.pen;
            for (const TrackJob &j : jobs) {
                if (!j.key)
                    continue;
                const auto key = qMakePair(j.key, spec.cacheKey);
                std::shared_ptr<const ProfileAttributeSampler::AttributeProfile> prof;
                if (const auto it = cacheSnapshot.constFind(key);
                    it != cacheSnapshot.constEnd() && *it) {
                    prof = *it;
                } else if (const auto ft = res.fresh.constFind(key); ft != res.fresh.constEnd()) {
                    prof = *ft;
                } else {
                    prof = std::make_shared<const ProfileAttributeSampler::AttributeProfile>(
                        spec.species.isEmpty()
                            ? ProfileAttributeSampler::fetch(j.plan, pathSnapshot, spec.attr)
                            : ProfileAttributeSampler::fetchSpecies(j.plan, pathSnapshot,
                                                                    spec.species, spec.isNode));
                    res.fresh.insert(key, prof);
                }
                TW::SourceProfile sp;
                sp.label = j.sourceId;
                sp.color = j.color;
                sp.primary = j.primary;
                sp.data = prof;
                t.sources.push_back(sp);
            }
            res.tracks.push_back(t);
            res.rowIds.push_back(spec.rowId);
        }
        return res;
    });

    // A layer deleted while the worker ran must not be cached or wired.
    QHash<SWMMResultsLayer *, QPointer<SWMMResultsLayer>> liveLayers;
    for (const TrackJob &j : jobs)
        liveLayers.insert(j.key, j.layer);
    auto *watcher = new QFutureWatcher<TracksResult>(this);
    connect(watcher, &QFutureWatcher<TracksResult>::finished, this,
            [this, watcher, cookie, liveLayers]() {
        if (cookie == m_trackLoadCookie) {
            const TracksResult r = watcher->result();
            for (auto it = r.fresh.constBegin(); it != r.fresh.constEnd(); ++it) {
                if (!liveLayers.value(it.key().first))
                    continue;
                m_attrCache.insert(it.key(), it.value());
                ensureCacheInvalidationWired(it.key().first);
            }
            m_trackRowIds = r.rowIds;
            m_tracks->setTracks(r.tracks);
            // Land the animated curve on the current period straight away.
            if (m_anim) {
                if (auto *primary = m_anim->primaryLayer())
                    m_tracks->setCurrentPeriod(
                        primary->periodIndexForDateTime(primary->currentDateTime()));
            }
        }
        watcher->deleteLater();
    });
    watcher->setFuture(future);
}

bool ProfilePlotDialog::saveProfileAs(const QString &name, QString *error)
{
    const auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    if (!m_model || !m_model->engine())
        return fail(tr("The model is closed."));
    if (name.trimmed().isEmpty() || m_routerPath.linkIds.isEmpty())
        return fail(tr("The profile needs a name and at least one link."));
    openswmmvis::project::ModelProfile profile{name.trimmed(), {}};
    for (int link : std::as_const(m_routerPath.linkIds))
        profile.links.append(QString::fromUtf8(swmm_link_id(m_model->engine(), link)));
    if (!m_binding->saveAs(name, error))
        return false;
    // Network profiles are also kept in the model, by name and pipes, for other SWMM tools.
    if (!openswmmvis::project::saveProfile(m_model->engine(), profile, error))
        return false;
    m_model->markEdited();
    return true;
}

void ProfilePlotDialog::promptSave(bool asNew)
{
    if (m_binding->isSaved() && !asNew) {
        QString error;
        if (!m_binding->save(&error))
            openswmmvis::ui::notifyUser(this, openswmmvis::ui::NoticeSeverity::Error,
                                        tr("The profile was not saved: %1").arg(error));
        return;
    }
    if (!m_model || !m_model->engine() || m_routerPath.nodes.size() < 2)
        return;
    const SWMM_Engine engine = m_model->engine();
    const QString suggested =
        m_binding->isSaved()
            ? tr("%1 (copy)").arg(m_binding->savedName())
            : tr("%1 to %2")
                  .arg(QString::fromUtf8(swmm_node_id(engine, m_routerPath.nodes.first())),
                       QString::fromUtf8(swmm_node_id(engine, m_routerPath.nodes.last())));
    bool accepted = false;
    const QString name =
        QInputDialog::getText(this, asNew ? tr("Save as new profile") : tr("Save Profile"),
                              tr("Profile name:"), QLineEdit::Normal, suggested, &accepted)
            .trimmed();
    if (!accepted || name.isEmpty())
        return;
    const auto saved = openswmmvis::project::readProfiles(engine);
    const bool exists = std::any_of(saved.cbegin(), saved.cend(),
                                    [&](const auto &profile) { return profile.name == name; });
    if (exists && QMessageBox::question(this, tr("Save Profile"),
                                        tr("Replace the saved profile %1?").arg(name)) !=
                      QMessageBox::Yes)
        return;
    QString error;
    if (!saveProfileAs(name, &error))
        openswmmvis::ui::notifyUser(this, openswmmvis::ui::NoticeSeverity::Error,
                                    tr("The profile was not saved: %1").arg(error));
}

void ProfilePlotDialog::setupSavedProfile()
{
    using openswmmvis::project::SavedProfileBinding;
    auto *store = m_projectWindow ? ProfileSectionStore::forOwner(m_projectWindow) : nullptr;
    m_binding = new SavedProfileBinding(
        store, [this] { return savedDefinition(); },
        [this](const ProfileSection::Definition &saved, QString *error) {
            const auto shown = savedDefinition();
            if (saved.kind != ProfileSection::ProfileKind::Network ||
                saved.networkLinks != shown.networkLinks) {
                if (error)
                    *error = tr("The saved profile follows other pipes than this one.");
                return false;
            }
            if (!m_options->fromJson(saved.displayOptions, error) ||
                !m_trackOptions->fromJson(saved.trackOptions, error))
                return false;
            if (saved.view)
                applyViewState(*saved.view);
            return true;
        },
        this);
    // Every edit a saved profile keeps reaches its entry.
    const auto edited = [this] { m_binding->captureChanged(); };
    connect(m_options, &ProfilePlotOptions::changed, m_binding, edited);
    connect(m_trackOptions, &ProfileAttributeTrackOptions::changed, m_binding, edited);
    connect(m_actMapMarker, &QAction::toggled, m_binding, edited);
    connect(m_plot, &ProfilePlotWidget::stationCursorChanged, m_binding, edited);
    connect(m_plot, &ProfilePlotWidget::visibleXRangeChanged, m_binding, edited);
    connect(m_gwStyle, &GroundwaterSectionStyle::changed, this, [this] {
        // The user's choice becomes the next profile's default; a saved view shown is not one.
        if (!m_applyingView)
            GroundwaterSectionStyle::shared()->fromJson(m_gwStyle->toJson());
        m_binding->captureChanged();
    });
    connect(m_binding, &SavedProfileBinding::bindingChanged, this,
            &ProfilePlotDialog::refreshSavedControls);
    connect(m_binding, &SavedProfileBinding::renamed, this,
            [this](const QString &name) { setWindowTitle(name); });
    connect(m_binding, &SavedProfileBinding::saveFailed, this, [this](const QString &error) {
        openswmmvis::ui::notifyUser(this, openswmmvis::ui::NoticeSeverity::Error,
                                    tr("The saved profile was not updated: %1").arg(error));
    });
    connect(m_saveAction, &QAction::triggered, this, [this] { promptSave(false); });
    connect(m_saveAsNewAction, &QAction::triggered, this, [this] { promptSave(true); });
    connect(m_revertAction, &QAction::triggered, this, [this] {
        QString error;
        if (!m_binding->revert(&error))
            openswmmvis::ui::notifyUser(this, openswmmvis::ui::NoticeSeverity::Error,
                                        tr("The profile was not reverted: %1").arg(error));
    });
    connect(m_savedListButton, &QToolButton::clicked, this,
            &ProfilePlotDialog::savedProfilesRequested);
    if (store)
        connect(store, &ProfileSectionStore::definitionsChanged, this,
                &ProfilePlotDialog::refreshSavedControls);
    refreshSavedControls();
}

void ProfilePlotDialog::refreshSavedControls()
{
    const bool saved = m_binding->isSaved();
    m_saveAction->setEnabled(m_binding->hasStore());
    m_revertAction->setEnabled(m_binding->canRevert());
    m_saveAction->setToolTip(
        saved ? tr("Saved as %1. It updates as you change it; Save sets the point Revert returns "
                   "to.")
                    .arg(m_binding->savedName())
              : tr("Save this profile in the project, and its pipes in the model"));
    if (saved && windowTitle() != m_binding->savedName())
        setWindowTitle(m_binding->savedName());
    QList<openswmmvis::project::ModelProfile> modelProfiles;
    if (m_model && m_model->engine())
        modelProfiles = openswmmvis::project::readProfiles(m_model->engine());
    auto *store = m_projectWindow ? ProfileSectionStore::forOwner(m_projectWindow, false) : nullptr;
    const auto entries = openswmmvis::project::savedProfileEntries(
        store ? store->definitions() : QVector<ProfileSection::Definition>{}, modelProfiles);
    m_savedListButton->setText(tr("Saved profiles (%1)").arg(entries.size()));
}

ProfileSection::Definition ProfilePlotDialog::savedDefinition() const
{
    ProfileSection::Definition shown;
    shown.kind = ProfileSection::ProfileKind::Network;
    shown.title = windowTitle();
    if (const SWMM_Engine engine = m_model ? m_model->engine() : nullptr) {
        for (int link : std::as_const(m_routerPath.linkIds))
            shown.networkLinks.append(QString::fromUtf8(swmm_link_id(engine, link)));
        for (int node : std::as_const(m_routerPath.nodes))
            shown.networkNodes.append(QString::fromUtf8(swmm_node_id(engine, node)));
    }
    shown.displayOptions = m_options->toJson();
    shown.trackOptions = m_trackOptions->toJson();
    shown.view = viewState();
    return shown;
}

ProfileSection::ViewState ProfilePlotDialog::viewState() const
{
    ProfileSection::ViewState view;
    view.markerShown = m_actMapMarker && m_actMapMarker->isChecked();
    const double station = m_plot->stationCursor();
    if (std::isfinite(station) && station >= 0.0)
        view.markerStation = station;
    view.zoom = ProfileSection::zoomOf(*m_plot);
    view.groundwater = m_gwStyle->toJson();
    return view;
}

void ProfilePlotDialog::applyViewState(const ProfileSection::ViewState &view)
{
    m_applyingView = true;
    if (std::isfinite(view.markerStation)) {
        m_plot->setStationCursor(view.markerStation);
        if (m_markerOverlay)
            placeMapMarker(m_plot->stationCursor());
    }
    m_actMapMarker->setChecked(view.markerShown);
    ProfileSection::applyZoom(*m_plot, view.zoom);
    if (!view.groundwater.isEmpty())
        m_gwStyle->fromJson(view.groundwater);
    m_applyingView = false;
}

bool ProfilePlotDialog::openSaved(const QString &id, QString *error)
{
    return m_binding->open(id, error);
}
