#include "core/swmmunits.h"
#include "history/changesetmodel.h"
#include "history/engineobjectdescriber.h"
#include "history/journalrecorder.h"
#include "history/scenarioservice.h"
#include "map/controlactionlabel.h"
#include "map/resultdeltasoverlay.h"
#include "map/scenariochangesoverlay.h"
#include "ui/dialogs/roofdeliverydialog.h"
#include "ui/panels/follownotice.h"
#include "ui/panels/resultdeltasbar.h"
#include "ui/panels/scenariocomparebar.h"
#include "ui/panels/sidebysideview.h"
#include "ui/widgets/maplegendcard.h"
#include "ui/dialogs/textlayersdialog.h"
#include "simulation/runpathresolver.h"
#include "simulation/simulationrunner.h" // outputs a model names, for Save As warnings
#include "core/enginestring.h"
#include "map/mapundostack.h"
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_scenario.h>
#include <QInputDialog>
#include <QMessageBox>
#include <QDateTime>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QStandardPaths>
#include "project/modelsnapshot.h"     // Keep values for a model the engine cannot reopen
#include "ui/dialogs/dialogregistry.h" // open editors closed before a units change
#include <openswmm/engine/openswmm_infrastructure.h>
#include "layers/roofdelivery.h"
#include "layers/traceanalysislayer.h"
#include "layers/particletracelayer.h"
/**
 * @file      swmmvisprojectwindow.cpp
 * @brief     MDI sub-window that hosts a single SWMM model session.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "swmmvisprojectwindow.h"
#include "ui/editors/dataobjectdraftsession.h"
#include "project/profilesectionstore.h"
#include "project/groundwaterrecipestore.h"
#include "plugins/extensionstateregistry.h"
#include "plugins/extensionviewaccess.h"

#include "swmmvis.h" // closeEvent's Save As hand-off (saveProjectWindowAs)
#include "map/mapcanvas.h"
#include "map/mapsurfacenotifier.h"
#include "layers/featurelayer.h" // the feature tools hold their target layer
#include "io/engineinputplugin.h"
#include "layers/gisrasterlayer.h"
#include "layers/tabulardatalayer.h"
#include "layers/timeserieslayer.h"
#include "layers/modelbackdroplayer.h"
#include "layers/modellabelslayer.h"
#include "project/modelannotations.h"
#include "layers/openswmmvislayer.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmm2dmeshlayer.h"
#include "layers/swmmresultslayer.h"   // Slice QA.2 — registry hookup
#include "layers/swmm2dresultslayer.h" // active 2D analysis layer
#include "mesh/meshenginesync.h"       // push mesh-layer edits into the engine before save
#include "mesh/inpmeshreader.h"        // parse a browsed-for .2dm on import
#include "mesh/inpmeshwriter.h"        // convert an SMS 2DM import to section format
#include "mesh/meshcellgeom.h"
#include "mesh/sms2dmreader.h"          // SMS / Aquaveo 2DM cards (G5)
#include "mesh/meshcellgeom.h"          // edgeSlotCount for the BC SoA size check
#include "mesh/inpmeshwriter.h"         // retarget [2D_MESH_FILE] after save
#include "output/outputstatsregistry.h" // Slice QA.2 — owns the registry
#include "project/openswmmvisworkspace.h"
#include "project/projectserializer.h" // Slice RB.1 — sidecar auto-create
#include "project/projectsaveoutputs.h"
#include "project/generatedmeshartifacts.h"
#include "project/projectsavevalidation.h"
#include "map/tools/maptoolfeaturedraw.h"
#include "map/tools/maptoolfeatureedit.h"
#include "map/tools/maptoolpan.h"
#include "scene/geoframe.h"
#include "scene/globeview.h"
#include "scene/terraindisplaymodel.h"
#include "map/tools/maptoolzoom.h"
#include "map/tools/maptoolselect.h"
#include "map/tools/maptoolselectpolygon.h"
#include "map/tools/maptoolidentify.h"
#include "map/tools/maptoolmeasure.h"
#include "map/tools/maptoolselectprofile.h"
#include "map/tools/maptooladdnode.h"
#include "map/tools/maptooladdvirtualnode.h"
#include "map/tools/maptooladdinletnode.h"
#include "map/tools/maptooladdlink.h"
#include "map/tools/maptooladdgage.h"
#include "map/tools/maptooladdsubcatchment.h"
#include "map/tools/maptooladdtext.h"
#include "map/tools/maptoolpick2dcells.h"
#include "map/tools/maptoolmeshprofile.h"
#include "map/tools/maptoolmeshselectvertex.h"
#include "map/tools/maptoolmeshselectedge.h"
#include "layers/annotationlayer.h"
#include "map/mapextent.h"
#include "map/spatialreferencesystem.h"
#include "ui/dialogs/crsselectiondialog.h"

#include "core/loadprogress.h"
#include "core/openswmmvislogmessage.h"
#include "core/preferencesmanager.h"
#include "core/unitsystem.h"
#include "map/openswmmvisscene.h"
#include "plugins/filefilterregistry.h"
#include "selection/gisselectionbridge.h"
#include "selection/selectionmanager.h"
#include "selection/selectionops.h"
#include "mesh/meshobjectref.h" // MeshCell ref parsing for cell highlight

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QFutureWatcher>
#include <QPointer>
#include <QtConcurrent/QtConcurrentRun>
#include <QGraphicsScene>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMetaObject>
#include <QPushButton>
#include <QScopeGuard>
#include <QSaveFile>
#include <QTextStream>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>
#include <filesystem>
#include <atomic>
#include <memory>
#include <exception>
#include <stdexcept>

#include "core/measurementunitmanager.h"

#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_spatial.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_tables.h>

namespace swmmunits = openswmmvis::core::units;

SWMMVisProjectWindow::SWMMVisProjectWindow(OpenSWMMVisWorkspace *workspace, const QString &filePath,
                                           QWidget *parent, const QUuid &instanceId,
                                           const QString &projectPath)
    : QMdiSubWindow(parent), mWorkspace(workspace)
{
    setProperty("extensionInstanceId", instanceId.isNull() ? QUuid::createUuid() : instanceId);
    setProperty("extensionProjectPath",
                projectPath.isEmpty() ? ProjectSerializer::sidecarPathFor(filePath) : projectPath);
    setAttribute(Qt::WA_DeleteOnClose);
    setMinimumSize(200, 150);
    mTerrainDisplay = new openswmmvis::scene::TerrainDisplayModel(this); // 3D globe viewer P3
    // NOTE: do NOT call setWindowFlags here. In TabbedView mode (the
    // .ui's default) re-flagging a QMdiSubWindow detaches it from the
    // tab stack and floats it as a free-standing window — not what we
    // want. The tab bar already renders the close X (tabsClosable=true)
    // and doesn't expose minimize/maximize on tabs, so the desired
    // "close-only, non-minimizable" affordance is the default.

    // Per-project services (parented to this window so they die with it)
    mUnits = new UnitSystem(this);
    mSelectionManager = new SelectionManager(this);
    mScenarioService = new openswmmvis::history::ScenarioService(this);
    connect(ProfileSectionStore::forOwner(this), &ProfileSectionStore::edited, this,
            [this] { setHasChanges(true); });
    connect(GroundwaterRecipeStore::forOwner(this), &GroundwaterRecipeStore::edited, this,
            [this] { setHasChanges(true); });
    // Slice QA.2 — per-project output-identity registry. Layers wire
    // themselves in / out below via the MapCanvas layerAdded /
    // layerRemoved signals.
    mStatsRegistry = new openswmmvis::OutputStatsRegistry(this);

    // Drive the 2D-results cell highlight from selection, keyed to the active
    // 2D results layer (results-analysis demarcation, Part E). Cell picks made
    // with MapToolPick2DCells land in the SelectionManager as MeshCell refs;
    // we mirror them onto the active 2D results layer only — never onto every
    // results layer (which is what the old mesh-toolbar path did).
    connect(mSelectionManager, &SelectionManager::selectionChanged, this,
            [this](const QSet<SWMMObjectRef> &, const QSet<SWMMObjectRef> &,
                   const QSet<SWMMObjectRef> &) { refreshActive2DCellHighlight(); });

    // Engine version — start from the persisted default (Preferences →
    // General → Default engine mode). The status-bar engine picker still
    // overrides per-project.
    {
        const QString defaultEngine = PreferencesManager::instance()->defaultEngineMode();
        if (!defaultEngine.isEmpty())
            mEngineVersion = defaultEngine;
    }

    // Canvas
    mCanvas = new MapCanvas(this);
    setWidget(mCanvas);
    // 3D globe viewer P2.4 (owner's answer to R1): the 3D Scene over the canvas by default.
    setMapRenderer(defaultMapRenderer());

    // SVBC round B — GIS feature layers ↔ selection bus, both directions.
    // A small owned QObject rather than inline lambdas (the SWMM bridge
    // below) so it is testable with a bare canvas + manager fixture. It
    // subscribes to layerAdded/layerRemoved itself, covering layers loaded
    // at any point in the window's life.
    new GisSelectionBridge(mSelectionManager, mCanvas, this);

    // Slice QA.2 — keep the stats registry in lockstep with the
    // canvas's SWMMResultsLayer set. layerAdded fires after the layer
    // is in the canvas's layer list; layerRemoved fires before removal
    // completes. The registry's register/unregister are idempotent so
    // either ordering is safe.
    connect(mCanvas, &MapCanvas::layerAdded, this, [this](OpenSWMMVisLayer *layer) {
        if (auto *rl = qobject_cast<SWMMResultsLayer *>(layer)) {
            mStatsRegistry->registerLayer(rl, rl->resultsFilePath());
            if (!rl->property("traceStoredRunId").toString().isEmpty())
                return;
            auto observe = [this, rl] {
                mStatsRegistry->contentOpened(rl, rl->resultsFilePath(), rl->isLive());
            };
            connect(rl, &SWMMResultsLayer::resultsOpened, this, observe);
            connect(rl, &SWMMResultsLayer::resultsFinalized, this, observe);
            connect(rl, &SWMMResultsLayer::resultsFilePathChanged, this, observe);
            observe();
        }
    });
    // 3D view (owner 2026-12-10): the Ground combo lists the document's terrains and its mesh.
    connect(mCanvas, &MapCanvas::layerAdded, this, [this](OpenSWMMVisLayer *layer) {
        if (qobject_cast<GISRasterLayer *>(layer))
            connect(layer, &OpenSWMMVisLayer::nameChanged, this, [this] { syncGroundChoices(); });
        syncGroundChoices();
    });
    // The canvas has already dropped the layer from layers() when this fires.
    connect(mCanvas, &MapCanvas::layerRemoved, this, [this] { syncGroundChoices(); });
    // Queued: after the Terrain tab, which takes the first raster that opens.
    connect(mCanvas, &MapCanvas::layerAdded, this, &SWMMVisProjectWindow::takeAwaitedTerrain,
            Qt::QueuedConnection);
    connect(mTerrainDisplay, &openswmmvis::scene::TerrainDisplayModel::terrainRequested, this,
            &SWMMVisProjectWindow::chooseTerrainByPath);
    // Online terrain: where the map is on the Earth, and what the user said about it.
    const auto syncOnlineAvailable = [this] {
        mTerrainDisplay->setOnlineAvailable(
            openswmmvis::scene::GeoFrame(mCanvas->canvasSRS()).isGlobe());
    };
    connect(mCanvas, &MapCanvas::canvasSRSChanged, this, syncOnlineAvailable);
    syncOnlineAvailable();
    connect(PreferencesManager::instance(), &PreferencesManager::preferenceChanged, this,
            [this](const QString &, const QString &key) {
                if (key == QLatin1String("OnlineTerrain"))
                    syncOnlineTerrain();
            });
    connect(mCanvas, &MapCanvas::layerAdded, this, [this](OpenSWMMVisLayer *layer) {
        if (auto *text = qobject_cast<OpenSWMMVisAnnotationLayer *>(layer)) {
            connect(text, &OpenSWMMVisAnnotationLayer::annotationsChanged, this,
                    [this] { setHasChanges(true); });
            connect(text, &OpenSWMMVisLayer::nameChanged, this, [this] { setHasChanges(true); });
            connect(text, &OpenSWMMVisLayer::visibilityChanged, this,
                    [this] { setHasChanges(true); });
            connect(text, &OpenSWMMVisLayer::opacityChanged, this, [this] { setHasChanges(true); });
            // The model's own [LABELS] layer is added as the model opens: it holds what the file
            // does, so adding it is no edit (#29). Its later changes still are, through the above.
            if (text->modelSection().isEmpty())
                setHasChanges(true);
        }
        if (auto *trace = qobject_cast<openswmmvis::trace::TraceAnalysisLayer *>(layer)) {
            connect(trace->traceStyle(), &OpenSWMM::Render::SublayerStyle::styleChanged, this,
                    [this] { setHasChanges(true); });
            for (auto *part : trace->sublayers())
                connect(part, &OpenSWMM::Render::ISublayer::invalidated, this,
                        [this] { setHasChanges(true); });
        }
        // A particle trace follows the frame cursor of the 2D results layer it was computed
        // from, whichever of the two the canvas receives first. Frame changes do not dirty
        // the project; style, visibility, opacity, name and row edits do.
        using openswmmvis::particles::ParticleTraceLayer;
        if (auto *trace = qobject_cast<ParticleTraceLayer *>(layer)) {
            for (auto *other : mCanvas->layers())
                if (auto *results = qobject_cast<SWMM2DResultsLayer *>(other);
                    results && trace->belongsTo(results->property("snoopy_h5_path").toString())) {
                    trace->followResults(results);
                    break;
                }
            connect(trace, &OpenSWMMVisLayer::nameChanged, this, [this] { setHasChanges(true); });
            connect(trace, &OpenSWMMVisLayer::visibilityChanged, this,
                    [this] { setHasChanges(true); });
            connect(trace, &OpenSWMMVisLayer::opacityChanged, this,
                    [this] { setHasChanges(true); });
            connect(trace, &OpenSWMMVisLayer::childrenChanged, this,
                    [this] { setHasChanges(true); });
            for (auto *part : trace->sublayers())
                connect(part, &OpenSWMM::Render::ISublayer::invalidated, this,
                        [this] { setHasChanges(true); });
            setHasChanges(true);
        }
        if (auto *results = qobject_cast<SWMM2DResultsLayer *>(layer)) {
            const QString h5 = results->property("snoopy_h5_path").toString();
            for (auto *other : mCanvas->layers())
                if (auto *trace = qobject_cast<ParticleTraceLayer *>(other);
                    trace && !trace->followedResults() && trace->belongsTo(h5))
                    trace->followResults(results);
        }
    });
    connect(mCanvas, &MapCanvas::layerRemoved, this, [this](OpenSWMMVisLayer *layer) {
        if (qobject_cast<OpenSWMMVisAnnotationLayer *>(layer) ||
            qobject_cast<openswmmvis::particles::ParticleTraceLayer *>(layer))
            setHasChanges(true);
        if (auto *rl = qobject_cast<SWMMResultsLayer *>(layer)) {
            mStatsRegistry->unregisterLayer(rl);
        }
    });

    // Model layer
    mModelLayer = new SWMMModelLayer(filePath, workspace);
    mModelLayer->setName(filePath.isEmpty() ? QStringLiteral("Untitled")
                                            : QFileInfo(filePath).baseName());
    mModelLayer->setVisible(!filePath.isEmpty());
    // Undo host for mediated edits made outside a map tool (the property
    // panel's inlet-usage rows), so they land on the same stack as every
    // map edit rather than mutating the engine unrecoverably.
    mModelLayer->setEditCanvas(mCanvas);
    mModelLayer->setUnitSystem(mUnits);

    // Mirror the prefs' link colors into the layer's per-link-type
    // symbol structs. The painter / GL renderers read the full QPen
    // straight from PreferencesManager so cap/join/style edits are
    // honored end-to-end (and outlets pick up their own pen, not the
    // conduit fallback); this mirror exists only for the QSG renderer
    // and SWMMResultsLayer, which still read fillColor / size off
    // conduitSymbol() etc.
    auto applyLinkColorsFromPreferences = [this]() {
        auto *prefs = PreferencesManager::instance();

        auto conduit = mModelLayer->conduitSymbol();
        conduit.fillColor = prefs->linkColor(QStringLiteral("conduit"));
        mModelLayer->setConduitSymbol(conduit);

        auto pump = mModelLayer->pumpSymbol();
        pump.fillColor = prefs->linkColor(QStringLiteral("pump"));
        mModelLayer->setPumpSymbol(pump);

        auto orifice = mModelLayer->orificeSymbol();
        orifice.fillColor = prefs->linkColor(QStringLiteral("orifice"));
        mModelLayer->setOrificeSymbol(orifice);

        auto weir = mModelLayer->weirSymbol();
        weir.fillColor = prefs->linkColor(QStringLiteral("weir"));
        mModelLayer->setWeirSymbol(weir);
    };
    applyLinkColorsFromPreferences();

    // Mirror per-node-type pen / brush / size into the layer's symbol
    // structs. The painter / GL / QSG paths all read fill, outline, and
    // size off the SWMMElementSymbol so one push here covers every
    // renderer. PreferencesManager::nodePen / nodeBrush / nodeSize
    // normalize their argument internally, so the lower-case kind keys
    // below match the canonical "Junction" / "Outfall" / … forms.
    auto applyNodeStyleFromPreferences = [this]() {
        auto *prefs = PreferencesManager::instance();
        const QString kinds[6] = {
            QStringLiteral("junction"),         QStringLiteral("outfall"),
            QStringLiteral("storage"),          QStringLiteral("divider"),
            QStringLiteral("virtual_junction"), QStringLiteral("inlet_junction"),
        };
        SWMMElementSymbol syms[6] = {
            mModelLayer->junctionSymbol(),        mModelLayer->outfallSymbol(),
            mModelLayer->storageSymbol(),         mModelLayer->dividerSymbol(),
            mModelLayer->virtualJunctionSymbol(), mModelLayer->inletJunctionSymbol(),
        };
        for (int i = 0; i < 6; ++i) {
            const QBrush fill = prefs->nodeBrush(kinds[i]);
            const QPen outline = prefs->nodePen(kinds[i]);
            const double sizePx = prefs->nodeSize(kinds[i]);
            syms[i].fillColor = fill.color();
            syms[i].outlineColor = outline.color();
            syms[i].outlineWidth = outline.widthF();
            syms[i].size = sizePx;
        }
        mModelLayer->setJunctionSymbol(syms[0]);
        mModelLayer->setOutfallSymbol(syms[1]);
        mModelLayer->setStorageSymbol(syms[2]);
        mModelLayer->setDividerSymbol(syms[3]);
        mModelLayer->setVirtualJunctionSymbol(syms[4]);
        mModelLayer->setInletJunctionSymbol(syms[5]);
        // The dashed connector overlay follows the inlet-junction color so
        // the relation and its node read as one thing (§3.2).
        auto connector = mModelLayer->inletConnectorSymbol();
        connector.fillColor = syms[5].fillColor;
        connector.outlineColor = syms[5].fillColor;
        mModelLayer->setInletConnectorSymbol(connector);
    };
    applyNodeStyleFromPreferences();

    connect(PreferencesManager::instance(), &PreferencesManager::preferenceChanged, this,
            [this, applyLinkColorsFromPreferences,
             applyNodeStyleFromPreferences](const QString &group, const QString &key) {
                if (group != QLatin1String("Rendering"))
                    return;
                if (key.startsWith(QLatin1String("LinkPen/"))) {
                    applyLinkColorsFromPreferences();
                    // Painter renderers consume linkPen() directly —
                    // kick a repaint so width/cap/join edits land
                    // immediately even when the color didn't change.
                    if (mModelLayer)
                        emit mModelLayer->repaintRequested();
                } else if (key.startsWith(QLatin1String("NodePen/")) ||
                           key.startsWith(QLatin1String("NodeBrush/")) ||
                           key.startsWith(QLatin1String("NodeSize/"))) {
                    applyNodeStyleFromPreferences();
                    if (mModelLayer)
                        emit mModelLayer->repaintRequested();
                }
            });

    // Hard-sync model-layer CRS → canvas CRS BEFORE addLayer. The "project
    // CRS" and the "SWMM model CRS" are conceptually a single thing;
    // whichever path mutates the SWMMModelLayer (LayerPropertiesDialog,
    // deserializer, direct setSRS during load) must drag the canvas with
    // it. Connecting before addLayer guarantees this lambda fires BEFORE
    // MapCanvas's per-layer srsChanged listener (added in addLayer) — so
    // the canvas SRS updates first, then the per-layer listener's
    // refreshScene + zoomToFullExtent runs against the correct canvas CRS
    // instead of stale geometry. Idempotent on same-authority repeats.
    connect(mModelLayer, &SWMMModelLayer::srsChanged, this,
            [this](SpatialReferenceSystem *layerSrs) {
                if (!layerSrs || !mCanvas)
                    return;
                followModelCrs(layerSrs);
                auto *canvasSrs = mCanvas->canvasSRS();
                if (canvasSrs && !canvasSrs->toAuthority().isEmpty() &&
                    canvasSrs->toAuthority() == layerSrs->toAuthority())
                    return;
                // Geographic layer (lat/lon degrees): adopting it as the
                // canvas CRS would render Plate Carrée — vertically
                // compressed at mid-latitudes. Keep the projected canvas
                // CRS (Web Mercator by default) so reprojection happens
                // at the layer→canvas boundary and aspect stays correct.
                if (layerSrs->isGeographic()) {
                    mCanvas->zoomToFullExtent(/*pushUndo=*/false);
                    return;
                }
                mCanvas->setCanvasSRS(new SpatialReferenceSystem(*layerSrs, mCanvas), true);
                // setCanvasSRS already fans out onCanvasCRSChanged to all
                // layers + emits canvasSRSChanged + refreshes the buffer;
                // refit so the user sees content at the new coordinates.
                // Part of the CRS change, not an undo step of its own.
                mCanvas->zoomToFullExtent(/*pushUndo=*/false);
            });

    mCanvas->addLayer(mModelLayer, false);

    connect(mModelLayer, &SWMMModelLayer::modelLoaded, this, &SWMMVisProjectWindow::modelLoaded);
    connect(mModelLayer, &SWMMModelLayer::modelLoadError, this,
            &SWMMVisProjectWindow::modelLoadError);

    // Dirty tracking for engine-state edits. SWMMVis::onRunSimulation gates
    // its pre-run auto-save on hasChanges(), so anything that mutates the
    // engine without setting this flag makes the run execute the stale .inp
    // on disk. Before this block the flag only moved for a handful of dialogs
    // (flow units, simulation options, climatology, user flags, CRS, offsets,
    // mesh), which left every map and editor edit invisible to the gate.
    //
    // modelEdited() is the dedicated dirty channel: everything that writes the
    // engine outside the layer's own object-lifecycle signals routes through
    // SWMMModelLayer::markEdited(). That covers node / vertex / polygon moves,
    // curve, time-series and pattern content edits, property-browser and
    // attribute-table value edits, and the comprehensive editors' registry
    // flushes. The lifecycle signals below stay wired because they carry adds,
    // deletes, renames, rule and OPTIONS writes that predate that channel.
    //
    // View-only signals (selection, render kinds, category order) are
    // deliberately excluded so panning and selecting never force a re-save of
    // a large model. Anything emitted while the engine is being adopted is
    // cleared by finishModelLoad(), which resets the flag after the load.
    connect(mModelLayer, &SWMMModelLayer::modelEdited, this, [this]() { setHasChanges(true); });
    connect(mModelLayer, &SWMMModelLayer::geometryChanged, this, [this]() { setHasChanges(true); });
    connect(mModelLayer, &SWMMModelLayer::roofDeliveryRequested, this,
            &SWMMVisProjectWindow::showRoofDelivery);
    // Rename has already re-keyed the layer's typed selection. Keep the canonical
    // cross-view bus coherent without disturbing same-name objects in another namespace.
    connect(mModelLayer, &SWMMModelLayer::objectRenamed, this,
            [this](const QString &oldName, const QString &newName, int kind) {
                SWMMObjectRef::ObjectType type = SWMMObjectRef::Unknown;
                switch (kind) {
                case SWMMModelLayer::kKindNode:
                    type = SWMMObjectRef::Node;
                    break;
                case SWMMModelLayer::kKindLink:
                    type = SWMMObjectRef::Link;
                    break;
                case SWMMModelLayer::kKindCatch:
                    type = SWMMObjectRef::Subcatchment;
                    break;
                case SWMMModelLayer::kKindGage:
                    type = SWMMObjectRef::RainGage;
                    break;
                default:
                    return;
                }
                auto selected = mSelectionManager->selection();
                if (selected.remove({type, oldName})) {
                    selected.insert({type, newName});
                    mSelectionManager->select(selected);
                }
            });
    connect(mModelLayer, &SWMMModelLayer::attributeChanged, this,
            [this](const QString &) { setHasChanges(true); });
    connect(mModelLayer, &SWMMModelLayer::optionsChanged, this,
            [this](const QStringList &) { setHasChanges(true); });
    connect(mModelLayer, &SWMMModelLayer::dataObjectsChanged, this,
            [this]() { setHasChanges(true); });
    connect(mModelLayer, &SWMMModelLayer::hydrographChanged, this,
            [this](const QString &) { setHasChanges(true); });
    connect(mModelLayer, &SWMMModelLayer::controlRulesChanged, this,
            [this](const QString &) { setHasChanges(true); });
    connect(mModelLayer, &SWMMModelLayer::transectChanged, this,
            [this](const QString &) { setHasChanges(true); });

    // The edit journal follows the undo stack (HydroCouple/openswmm.gui#20, G4): each command
    // that changes the model, as the signals above report, is journaled for the commit message.
    {
        using openswmmvis::history::JournalRecorder;
        const QPointer<openswmmvis::history::ScenarioService> service(mScenarioService);
        JournalRecorder::Sinks sinks;
        sinks.append = [service](const QString &text, const QString &refs) {
            if (service)
                service->journalAppend(text, refs);
        };
        sinks.undo = [service](const QString &text) {
            if (service)
                service->journalUndo(text);
        };
        sinks.redo = [service](const QString &text) {
            if (service)
                service->journalRedo(text);
        };
        auto *recorder = new JournalRecorder(mCanvas->undoStack(), sinks, this);
        const auto changed = [recorder] { recorder->noteModelChange(); };
        connect(mModelLayer, &SWMMModelLayer::modelEdited, recorder, changed);
        connect(mModelLayer, &SWMMModelLayer::geometryChanged, recorder, changed);
        connect(mModelLayer, &SWMMModelLayer::attributeChanged, recorder, changed);
        connect(mModelLayer, &SWMMModelLayer::optionsChanged, recorder, changed);
        connect(mModelLayer, &SWMMModelLayer::typesChanged, recorder, changed);
        connect(mModelLayer, &SWMMModelLayer::dataObjectsChanged, recorder, changed);
        connect(mModelLayer, &SWMMModelLayer::hydrographChanged, recorder, changed);
        connect(mModelLayer, &SWMMModelLayer::controlRulesChanged, recorder, changed);
        connect(mModelLayer, &SWMMModelLayer::transectChanged, recorder, changed);
        connect(mModelLayer, &SWMMModelLayer::objectRenamed, recorder,
                [recorder](const QString &oldName, const QString &newName, int kind) {
                    // The history's object kinds; a rename journaled with its old ID lets the
                    // compare show it as a rename.
                    const char *name = kind == SWMMModelLayer::kKindNode    ? "node"
                                       : kind == SWMMModelLayer::kKindLink  ? "link"
                                       : kind == SWMMModelLayer::kKindCatch ? "subcatchment"
                                       : kind == SWMMModelLayer::kKindGage  ? "gage"
                                                                            : nullptr;
                    if (name)
                        recorder->noteRename(QLatin1String(name), oldName, newName);
                    else
                        recorder->noteModelChange();
                });
        connect(mScenarioService, &openswmmvis::history::ScenarioService::committed, recorder,
                &JournalRecorder::markCommitted);
    }

    // Tools — each tool is bound to mCanvas at construction
    mPanTool = new OpenSWMMVisMapToolPan(mCanvas, this);
    mZoomInTool = new OpenSWMMVisMapToolZoom(mCanvas, this);
    mZoomInTool->setZoomInMode(true);
    mZoomOutTool = new OpenSWMMVisMapToolZoom(mCanvas, this);
    mZoomOutTool->setZoomInMode(false);
    mSelectTool = new OpenSWMMVisMapToolSelect(mCanvas, this);
    mSelectPolygonTool = new OpenSWMMVisMapToolSelectPolygon(mCanvas, this);
    mMeasureTool = new OpenSWMMVisMapToolMeasure(mCanvas, this);
    mIdentifyTool = new OpenSWMMVisMapToolIdentify(mCanvas, this);
    mSelectProfileTool = new OpenSWMMVisMapToolSelectProfile(mCanvas, this);
    // SWMM_NODE_JUNCTION=0, OUTFALL=1, STORAGE=2, DIVIDER=3
    // Pass element-kind keys so tools read the configurable prefix from PreferencesManager.
    mAddJunctionTool = new OpenSWMMVisMapToolAddNode(mCanvas, 0, QStringLiteral("junction"), this);
    mAddVirtualJunctionTool = new OpenSWMMVisMapToolAddVirtualNode(mCanvas, this);
    mAddInletJunctionTool = new OpenSWMMVisMapToolAddInletNode(mCanvas, this);
    mAddOutfallTool = new OpenSWMMVisMapToolAddNode(mCanvas, 1, QStringLiteral("outfall"), this);
    mAddStorageTool = new OpenSWMMVisMapToolAddNode(mCanvas, 2, QStringLiteral("storage"), this);
    mAddLidTool = new OpenSWMMVisMapToolAddNode(mCanvas, 2, QStringLiteral("storage"), this);
    connect(mAddLidTool, &OpenSWMMVisMapToolAddNode::nodeAdded, this,
            [this](const QString &name, int, double, double) {
                if (!mModelLayer || !mModelLayer->engine() || !mCanvas->undoStack())
                    return;
                const auto eng = mModelLayer->engine();
                const int node = swmm_node_index(eng, name.toUtf8().constData());
                int control = -1;
                double saturation = 0.0;
                if (swmm_node_get_lid(eng, node, &control, &saturation) != SWMM_OK || control < 0)
                    return;
                QStringList destinations{tr("Do not add")};
                for (int i = 0; i < swmm_node_count(eng); ++i) {
                    int otherControl = -1;
                    double sat = 0;
                    swmm_node_get_lid(eng, i, &otherControl, &sat);
                    if (i != node && otherControl < 0)
                        destinations.append(QString::fromUtf8(swmm_node_id(eng, i)));
                }
                if (destinations.size() < 2)
                    return;
                int numbered = 0;
                SWMM_LidNodeLayer first{};
                swmm_lid_node_layer_get(eng, control, 0, &first);
                for (int i = 0; i < swmm_lid_node_layer_count(eng, control); ++i) {
                    SWMM_LidNodeLayer row{};
                    swmm_lid_node_layer_get(eng, control, i, &row);
                    numbered += row.kind != 3;
                }
                for (int kind : {2, 3}) {
                    bool ok = false;
                    const auto target =
                        QInputDialog::getItem(this, tr("LID outlet"),
                                              kind == 2 ? tr("Underdrain orifice destination")
                                                        : tr("Overflow weir destination"),
                                              destinations, 0, false, &ok);
                    if (!ok || target == destinations.first())
                        continue;
                    const QString prefix = name + (kind == 2 ? QStringLiteral("_underdrain")
                                                             : QStringLiteral("_overflow"));
                    QString id = prefix;
                    for (int suffix = 2; swmm_link_index(eng, id.toUtf8().constData()) >= 0;
                         ++suffix)
                        id = prefix + QString::number(suffix);
                    auto *command =
                        new AddLinkCommand(mModelLayer, id, kind, name, target, {}, mCanvas);
                    command->setLidAnchor(kind == 2 ? numbered : 1, kind == 3 && first.kind != 0);
                    mCanvas->undoStack()->push(command);
                }
            });
    mAddDividerTool = new OpenSWMMVisMapToolAddNode(mCanvas, 3, QStringLiteral("divider"), this);
    // SWMM_LINK: 0=Conduit, 1=Pump, 2=Orifice, 3=Weir, 4=Outlet
    mAddConduitTool = new OpenSWMMVisMapToolAddLink(mCanvas, 0, QStringLiteral("conduit"), this);
    mAddPumpTool = new OpenSWMMVisMapToolAddLink(mCanvas, 1, QStringLiteral("pump"), this);
    mAddOrificeTool = new OpenSWMMVisMapToolAddLink(mCanvas, 2, QStringLiteral("orifice"), this);
    mAddWeirTool = new OpenSWMMVisMapToolAddLink(mCanvas, 3, QStringLiteral("weir"), this);
    mAddOutletTool = new OpenSWMMVisMapToolAddLink(mCanvas, 4, QStringLiteral("outlet"), this);
    mAddGageTool = new OpenSWMMVisMapToolAddGage(mCanvas, this);
    mAddSubcatchTool = new OpenSWMMVisMapToolAddSubcatchment(mCanvas, this);
    // Annotation layer is lazy — created on first text placement or on
    // project restore — so projects with no annotations stay tidy in the
    // layer tree. The AddText tool is also lazy; activateAddTextTool()
    // wires both before flipping the tool active.
    mAnnotationLayer = nullptr;
    mAddTextTool = nullptr;

    // Terrain Z readout: sample, convert to model vertical units, push to canvas.
    connect(mCanvas, &MapCanvas::cursorPositionChanged, this, [this](double mapX, double mapY) {
        if (!mActiveTerrain) {
            mCanvas->setTerrainElevation({});
            return;
        }
        bool ok = false;
        const double zRaw = mActiveTerrain->valueAt(mapX, mapY, mCanvas->canvasSRS(), 1, &ok);
        // Convert from raster vertical unit to model vertical unit so
        // the displayed value and the node/link invert elevations are
        // in the same unit system.
        const double zModel = zRaw * mTerrainVertFactor;
        mCanvas->setTerrainElevation(ok ? std::optional<double>(zModel) : std::optional<double>{});
        mCanvas->setTerrainUnit(mUnits->depthLabel());
    });

    // Canvas label shows model vertical unit (Z is already converted above).
    mCanvas->setTerrainUnit(mUnits->depthLabel());

    // Recompute the vertical factor and update the canvas unit label whenever
    // the project's flow units change (e.g., user switches CFS ↔ CMS).
    connect(mUnits, &UnitSystem::unitsChanged, this, [this](swmm_FlowUnitsProperty) {
        const double rasterToSI = (mTerrainVertUnit == QLatin1String("ft")) ? swmmunits::kFtToM : 1.0;
        const double modelToSI = mUnits->isSI() ? 1.0 : swmmunits::kFtToM;
        mTerrainVertFactor = rasterToSI / modelToSI;
        mCanvas->setTerrainUnit(mUnits->depthLabel());
        // Re-propagate updated factor to map tools.
        for (auto *t :
             {mAddJunctionTool, mAddOutfallTool, mAddStorageTool, mAddLidTool, mAddDividerTool})
            if (t)
                t->setTerrain(mActiveTerrain, mTerrainNodeOffset, mTerrainVertFactor);
        for (auto *t :
             {mAddConduitTool, mAddPumpTool, mAddOrificeTool, mAddWeirTool, mAddOutletTool})
            if (t)
                t->setTerrain(mActiveTerrain, mTerrainLinkOffset, mTerrainVertFactor);
    });

    // ---------------------------------------------------------------------------
    // Measure tool floating panel (child of mCanvas, shown/hidden by tool state)
    // ---------------------------------------------------------------------------
    {
        mMeasurePanel = new QFrame(mCanvas);
        mMeasurePanel->setFrameStyle(QFrame::StyledPanel | QFrame::Raised);
        mMeasurePanel->setAutoFillBackground(true);

        QHBoxLayout *panelLayout = new QHBoxLayout(mMeasurePanel);
        panelLayout->setContentsMargins(6, 3, 6, 3);
        panelLayout->setSpacing(6);

        panelLayout->addWidget(new QLabel(QStringLiteral("Mode:"), mMeasurePanel));

        mMeasureModeCombo = new QComboBox(mMeasurePanel);
        mMeasureModeCombo->addItem(QStringLiteral("Distance"),
                                   QVariant::fromValue(static_cast<int>(MeasureMode::Distance)));
        mMeasureModeCombo->addItem(QStringLiteral("Area"),
                                   QVariant::fromValue(static_cast<int>(MeasureMode::Area)));
        panelLayout->addWidget(mMeasureModeCombo);

        panelLayout->addWidget(new QLabel(QStringLiteral("Units:"), mMeasurePanel));

        mMeasureUnitCombo = new QComboBox(mMeasurePanel);
        panelLayout->addWidget(mMeasureUnitCombo);

        mMeasureTotalLabel = new QLabel(QStringLiteral("0.00 m"), mMeasurePanel);
        mMeasureTotalLabel->setMinimumWidth(110);
        mMeasureTotalLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        panelLayout->addWidget(mMeasureTotalLabel);

        QPushButton *clearBtn = new QPushButton(QStringLiteral("Clear"), mMeasurePanel);
        clearBtn->setObjectName(QStringLiteral("measureClearButton"));
        panelLayout->addWidget(clearBtn);

        mMeasurePanel->adjustSize();
        mMeasurePanel->hide();

        // Mode combo → update tool + repopulate unit combo
        connect(mMeasureModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this](int idx) {
                    if (!mMeasureTool)
                        return;
                    const auto mode = (idx == 0) ? MeasureMode::Distance : MeasureMode::Area;
                    mMeasureTool->setMode(mode);
                    updateMeasureUnitCombo();
                });

        // Unit combo → update tool
        connect(mMeasureUnitCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this](int idx) {
                    if (!mMeasureTool || idx < 0)
                        return;
                    if (mMeasureTool->mode() == MeasureMode::Distance)
                        mMeasureTool->setDistanceUnit(
                            static_cast<MeasurementUnitManager::DistanceUnit>(idx));
                    else
                        mMeasureTool->setAreaUnit(
                            static_cast<MeasurementUnitManager::AreaUnit>(idx));
                });

        // Clear button → reset measurement
        connect(clearBtn, &QPushButton::clicked, mMeasureTool,
                &OpenSWMMVisMapToolMeasure::clearMeasurement);

        // Total label ← tool total
        connect(mMeasureTool, &OpenSWMMVisMapToolMeasure::totalChanged, this, [this](double total) {
            if (!mMeasurePanel->isVisible())
                return;
            QString sym;
            if (mMeasureTool->mode() == MeasureMode::Distance)
                sym = MeasurementUnitManager::distanceUnitSymbol(mMeasureTool->distanceUnit());
            else
                sym = MeasurementUnitManager::areaUnitSymbol(mMeasureTool->areaUnit());
            mMeasureTotalLabel->setText(QStringLiteral("%1 %2").arg(total, 0, 'f', 2).arg(sym));
        });

        // Show/hide + initialize combos when the active tool changes
        connect(mCanvas, &MapCanvas::activeToolChanged, this, [this](OpenSWMMVisMapTool *tool) {
            const bool isMeasure = (tool == mMeasureTool);
            if (isMeasure) {
                // Sync mode combo to tool's current mode without triggering slots
                QSignalBlocker mb(mMeasureModeCombo);
                mMeasureModeCombo->setCurrentIndex(
                    mMeasureTool->mode() == MeasureMode::Distance ? 0 : 1);
                updateMeasureUnitCombo();
            }
            mMeasurePanel->setVisible(isMeasure);
            if (isMeasure)
                repositionMeasurePanel();
        });

        // Reposition when canvas resizes
        mCanvas->installEventFilter(this);
    }
    setupScenarioCompare();
    setupResultDeltas();

    // Auto-length is always on: conduit lengths and subcatchment areas follow
    // their map geometry whenever it is drawn or edited. Map tools and undo
    // commands read this canvas property; a command without a canvas (headless
    // use) keeps the creation defaults instead.
    mCanvas->setProperty("autoLength", true);

    // Default tool is driven by the PreferencesManager's `defaultTool`
    // key (Slice V). Out-of-the-box default is "Select" — legacy EPA
    // SWMM matches, and it lets the user click objects immediately on
    // load. Unknown values fall back to Select.
    {
        const QString defTool = PreferencesManager::instance()->defaultTool();
        if (defTool == QStringLiteral("Pan"))
            mCanvas->setActiveTool(mPanTool);
        else if (defTool == QStringLiteral("Zoom"))
            mCanvas->setActiveTool(mZoomInTool);
        else
            mCanvas->setActiveTool(mSelectTool);
    }

    // Window title
    setWindowTitle(filePath.isEmpty() ? QStringLiteral("Untitled")
                                      : QFileInfo(filePath).baseName());

    // Native state is registered once per window, independently of which plugins
    // enumerate facades. All services used by registration listeners exist now.
    mExtensionRegistry = openswmmvis::ExtensionStateRegistry::instance();
    if (mExtensionRegistry) {
        mExtensionRegistry->registerSession(
            this, {property("extensionInstanceId").toUuid(), windowTitle(), modelFilePath(),
                   property("extensionProjectPath").toString(), hasChanges(),
                   mModelLayer ? mModelLayer->editRevision() : 0});
    }
    connect(this, &QWidget::windowTitleChanged, this, [this] { updateExtensionSession(); });
    if (mModelLayer) {
        const auto modelChanged = [this] {
            updateExtensionSession(OpenSWMM::Sdk::StateChange::Model);
        };
        connect(mModelLayer, &SWMMModelLayer::modelEdited, this, modelChanged);
        connect(mModelLayer, &SWMMModelLayer::attributeChanged, this, modelChanged);
        connect(mModelLayer, &SWMMModelLayer::geometryChanged, this, modelChanged);
        connect(mModelLayer, &SWMMModelLayer::optionsChanged, this, modelChanged);
        connect(mModelLayer, &SWMMModelLayer::modelFilePathChanged, this,
                [this] { updateExtensionSession(); });
    }
    connect(mSelectionManager, &SelectionManager::selectionChanged, this,
            [this] { updateExtensionSession(OpenSWMM::Sdk::StateChange::Selection); });
    const auto viewportState = [this] {
        return std::make_pair(mCanvas->extent(),
                              mCanvas->canvasSRS() ? mCanvas->canvasSRS()->toWkt() : QString{});
    };
    auto lastViewport = std::make_shared<decltype(viewportState())>(viewportState());
    const auto viewportChanged = [this, viewportState, lastViewport] {
        const auto current = viewportState();
        if (current == *lastViewport)
            return;
        *lastViewport = current;
        updateExtensionSession(OpenSWMM::Sdk::StateChange::Viewport);
    };
    connect(mCanvas, &MapCanvas::extentChanged, this, viewportChanged);
    connect(mCanvas, &MapCanvas::scaleChanged, this, viewportChanged);
    connect(mCanvas, &MapCanvas::canvasSRSChanged, this, viewportChanged);
    const auto layersChanged = [this] {
        updateExtensionSession(OpenSWMM::Sdk::StateChange::Layers);
    };
    connect(mCanvas, &MapCanvas::layerAdded, this, layersChanged);
    connect(mCanvas, &MapCanvas::layerRemoved, this, layersChanged);
    const auto resultsChanged = [this] {
        updateExtensionSession(OpenSWMM::Sdk::StateChange::Results);
    };
    connect(this, &SWMMVisProjectWindow::activeResultsLayerChanged, this, resultsChanged);
    connect(this, &SWMMVisProjectWindow::active2DResultsLayerChanged, this, resultsChanged);
    // Sealed-lid blowout markers follow the active 2D results layer's shown frame.
    connect(this, &SWMMVisProjectWindow::active2DResultsLayerChanged, this,
            [this](SWMM2DResultsLayer *layer) {
                delete mLidMarkerBinding.data();
                mLidMarkerBinding = new QObject(this);
                if (layer) {
                    connect(layer, &SWMM2DResultsLayer::currentTimeChanged, mLidMarkerBinding,
                            [this] { refreshBlownOutLidMarkers(); });
                    connect(layer, &SWMM2DResultsLayer::sourceChanged, mLidMarkerBinding,
                            [this] { refreshBlownOutLidMarkers(); });
                }
                refreshBlownOutLidMarkers();
            });
    connect(mCanvas, &MapCanvas::layerAdded, this, [this] { refreshBlownOutLidMarkers(); });
    connect(mCanvas, &MapCanvas::layerRemoved, this, [this] { refreshBlownOutLidMarkers(); });
    new openswmmvis::ExtensionViewAccess(this);
}

void SWMMVisProjectWindow::refreshBlownOutLidMarkers()
{
    if (mClosing || !mCanvas)
        return;
    SWMM2DResultsLayer *results = active2DResultsLayer();
    QStringList blown;
    const bool lids = results && results->source() &&
                      results->source()->readBlownOutLidsAt(results->currentTimeIndex(), blown);
    const QSet<QString> nodes(blown.cbegin(), blown.cend());
    for (OpenSWMMVisLayer *layer : mCanvas->layers())
        if (auto *mesh = qobject_cast<SWMM2DMeshLayer *>(layer))
            mesh->setBlownOutNodes(nodes, lids);
}

SWMMVisProjectWindow::~SWMMVisProjectWindow()
{
    // Docked plot views outlive the document's widget tree. Direct deletion
    // (including main-window shutdown) must notify them while the canvas and
    // result layers still exist, just like an accepted closeEvent does.
    if (!mClosing) {
        mClosing = true;
        if (mExtensionRegistry)
            mExtensionRegistry->beginClosing(extensionSessionId());
        emit aboutToClose();
    }
    if (!mSideBySideFolder.isEmpty())
        QDir(mSideBySideFolder).removeRecursively();
}

QUuid SWMMVisProjectWindow::extensionSessionId() const
{
    return property("extensionSessionId").toUuid();
}

void SWMMVisProjectWindow::setExtensionProjectIdentity(const QUuid &instanceId,
                                                       const QString &projectPath)
{
    if (!instanceId.isNull())
        setProperty("extensionInstanceId", instanceId);
    setProperty("extensionProjectPath", projectPath);
    updateExtensionSession();
}

void SWMMVisProjectWindow::updateExtensionSession(OpenSWMM::Sdk::StateChanges changes)
{
    if (!mExtensionRegistry)
        return;
    mExtensionRegistry->updateSession(extensionSessionId(),
                                      {property("extensionInstanceId").toUuid(), windowTitle(),
                                       modelFilePath(), property("extensionProjectPath").toString(),
                                       hasChanges(), mModelLayer ? mModelLayer->editRevision() : 0},
                                      changes);
}

void SWMMVisProjectWindow::beginExtensionOpen()
{
    mExtensionOpenBarrier = true;
}

void SWMMVisProjectWindow::completeExtensionOpen()
{
    mExtensionOpenBarrier = false;
    if (mClosing || !mExtensionLoadPending)
        return;
    mExtensionLoadPending = false;
    updateExtensionSession();
    if (auto *views = openswmmvis::ExtensionViewAccess::find(this))
        views->refresh();
    if (mExtensionRegistry)
        mExtensionRegistry->finishLoad(extensionSessionId(), mExtensionLoadGeneration, true);
}

quint64 SWMMVisProjectWindow::beginExtensionLoad()
{
    if (!property("extensionWriteLease").toString().isEmpty() ||
        property("extensionReadLeases").toInt() > 0 || property("extensionRunCount").toInt() > 0)
        return 0;
    const quint64 generation =
        mExtensionRegistry ? mExtensionRegistry->beginLoad(extensionSessionId()) : 0;
    if (generation || !mExtensionRegistry) {
        mExtensionLoadPending = false;
        mExtensionLoadGeneration = generation;
    }
    return generation;
}

void SWMMVisProjectWindow::settleExtensionLoad(quint64 generation, bool ok, const QString &error)
{
    if (mClosing || generation != mExtensionLoadGeneration || !mExtensionRegistry)
        return;
    updateExtensionSession();
    if (ok && mExtensionOpenBarrier) {
        mExtensionLoadPending = true;
        return;
    }
    mExtensionLoadPending = false;
    if (auto *views = openswmmvis::ExtensionViewAccess::find(this))
        views->refresh();
    mExtensionRegistry->finishLoad(extensionSessionId(), generation, ok, error);
}

MapCanvas *SWMMVisProjectWindow::canvas() const
{
    return mCanvas;
}
SWMMModelLayer *SWMMVisProjectWindow::modelLayer() const
{
    return mModelLayer;
}
UnitSystem *SWMMVisProjectWindow::unitSystem() const
{
    return mUnits;
}
SelectionManager *SWMMVisProjectWindow::selectionManager() const
{
    return mSelectionManager;
}

void SWMMVisProjectWindow::reloadElevationOffsetModeFromEngine()
{
    if (!mModelLayer || !mModelLayer->engine())
        return;
    char buf[32] = {};
    if (swmm_options_get(mModelLayer->engine(), "LINK_OFFSETS", buf, sizeof(buf)) == 0) {
        mElevationOffsetMode =
            QString(buf).trimmed().compare("ELEVATION", Qt::CaseInsensitive) == 0;
    }
}

void SWMMVisProjectWindow::setElevationOffsetMode(bool elevation)
{
    if (mElevationOffsetMode == elevation)
        return;
    mElevationOffsetMode = elevation;

    if (mModelLayer && mModelLayer->engine()) {
        swmm_options_set(mModelLayer->engine(), "LINK_OFFSETS", elevation ? "ELEVATION" : "DEPTH");
        setHasChanges(true);
    }

    emit offsetModeChanged(elevation);
}

void SWMMVisProjectWindow::convertLinkOffsets(bool toElevation, bool convertValues)
{
    if (!mModelLayer)
        return;
    mModelLayer->convertLinkOffsets(toElevation, convertValues);
    setHasChanges(true);
}

namespace
{
/** Abbreviation of a swmm_FlowUnitsProperty value, or empty when it names none. */
QString flowUnitName(int units)
{
    return units >= swmm_CFS && units <= swmm_MLD
               ? UnitSystem::flowUnitLabelFor(static_cast<swmm_FlowUnitsProperty>(units))
               : QString();
}

bool flowUnitsSi(int units)
{
    return units >= swmm_CMS;
}

/** Plain-text lines of a units-change report (the prompt's Details and the review file). */
QStringList unitsChangeLines(const SWMMModelLayer::UnitsChangeReport &r)
{
    QStringList sections, rules, reviews;
    for (const auto &row : r.rows) {
        if (row.kind == 0)
            sections << QStringLiteral("  [%1]  %2").arg(row.subject).arg(row.count);
        else if (row.kind == 1)
            rules << QStringLiteral("  RULE %1\n    before: %2\n    after:  %3")
                         .arg(row.subject,
                              QString(row.before).replace('\n', QStringLiteral("\n            ")),
                              QString(row.after).replace('\n', QStringLiteral("\n            ")));
        else
            reviews << QStringLiteral("  %1: %2  (%3)").arg(row.subject, row.before, row.after);
    }
    QStringList out;
    if (!sections.isEmpty())
        out << QObject::tr("Sections (values):") << sections;
    if (!rules.isEmpty())
        out << QObject::tr("Control rules:") << rules;
    if (!reviews.isEmpty())
        out << QObject::tr("Left unchanged for review:") << reviews;
    return out;
}
} // namespace

bool SWMMVisProjectWindow::requestFlowUnitsChange(int flowUnits, QWidget *dialogParent)
{
    SWMM_Engine engine = mModelLayer ? mModelLayer->engine() : nullptr;
    const int from = mUnits ? static_cast<int>(mUnits->flowUnits()) : -1; // synced from the model
    if (!engine || from < 0 || flowUnits == from || flowUnitName(flowUnits).isEmpty())
        return false;

    SWMMModelLayer::UnitsChangeReport convert;
    mModelLayer->changeFlowUnits(flowUnits, true, true, &convert);
    const QString fromName = flowUnitName(from), toName = flowUnitName(flowUnits);
    if (convert.blocked) {
        QMessageBox::warning(
            dialogParent, tr("Change Flow Units"),
            tr("The 2D mesh is stored in feet, so the project stays in US units "
               "(CFS, GPM or MGD). Mesh and map coordinates are never rescaled.\n\n"
               "A change within US units is still allowed."));
        return false;
    }
    if (convert.status != SWMM_OK) {
        QMessageBox::warning(dialogParent, tr("Change Flow Units"),
                             tr("The engine refused the change (code %1).").arg(convert.status));
        return false;
    }
    // Nothing carries a unit yet: converting and keeping are the same (legacy switches freely).
    if (convert.valuesChanged == 0 && convert.rulesChanged == 0 && convert.reviewItems == 0) {
        QString error;
        const bool ok = applyFlowUnitsChange(flowUnits, OptionChange::Convert, &error);
        if (!ok && !error.isEmpty())
            QMessageBox::warning(dialogParent, tr("Change Flow Units"), error);
        return ok;
    }

    const bool sameSystem = flowUnitsSi(from) == flowUnitsSi(flowUnits);
    QStringList info;
    info
        << tr("<b>Convert values</b>: %1 values in %2 sections are restated in %3; the model stays "
              "physically the same.")
               .arg(convert.valuesChanged)
               .arg(convert.sectionsChanged)
               .arg(toName);
    if (convert.rulesChanged > 0)
        info << tr("%n control rule(s) get converted thresholds (see Details).", nullptr,
                   convert.rulesChanged);
    info << tr("<b>Keep values</b>: the numbers stay and are read in %1, so the model changes "
               "(use it when the numbers were already in %1).")
                .arg(toName);
    if (sameSystem)
        info << tr("A change within %1 units affects flow values only.")
                    .arg(flowUnitsSi(from) ? tr("SI") : tr("US"));
    if (convert.reviewItems > 0)
        info << tr("%n item(s) cannot be converted safely and are left unchanged for your review "
                   "(see Details; a report is written beside the model).",
                   nullptr, convert.reviewItems);
    info << tr("Open dialogs are closed and the undo history is cleared.");

    QMessageBox box(QMessageBox::Question, tr("Change Flow Units"),
                    tr("Change flow units from %1 to %2?").arg(fromName, toName),
                    QMessageBox::NoButton, dialogParent);
    box.setTextFormat(Qt::RichText);
    box.setInformativeText(info.join(QStringLiteral("<br><br>")));
    box.setDetailedText(unitsChangeLines(convert).join('\n'));
    auto *convertButton = box.addButton(tr("Convert values"), QMessageBox::AcceptRole);
    convertButton->setObjectName(QStringLiteral("unitsConvertButton"));
    auto *keepButton = box.addButton(tr("Keep values"), QMessageBox::DestructiveRole);
    keepButton->setObjectName(QStringLiteral("unitsKeepButton"));
    auto *cancelButton = box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(cancelButton);
    box.setEscapeButton(cancelButton);
    box.exec();

    const OptionChange choice = box.clickedButton() == convertButton ? OptionChange::Convert
                                : box.clickedButton() == keepButton  ? OptionChange::Keep
                                                                     : OptionChange::Cancel;
    if (choice == OptionChange::Cancel)
        return false;
    QString error;
    const bool ok = applyFlowUnitsChange(flowUnits, choice, &error);
    if (!ok && !error.isEmpty())
        QMessageBox::warning(dialogParent, tr("Change Flow Units"), error);
    return ok;
}

bool SWMMVisProjectWindow::applyFlowUnitsChange(int flowUnits, OptionChange choice, QString *error)
{
    const auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    if (choice == OptionChange::Cancel)
        return fail({});
    SWMM_Engine engine = mModelLayer ? mModelLayer->engine() : nullptr;
    const int from = mUnits ? static_cast<int>(mUnits->flowUnits()) : -1; // synced from the model
    if (!engine || from < 0)
        return fail(tr("No model is open."));
    if (flowUnits == from || flowUnitName(flowUnits).isEmpty())
        return fail({});

    // Open editors hold copies of the values that are about to change (plan section 3.6).
    using openswmmvis::ui::DialogRegistry;
    for (const auto &dialog : DialogRegistry::instance()->openDialogs())
        if (dialog && dialog->isVisible())
            dialog->close();
    for (const auto &dialog : DialogRegistry::instance()->openDialogs())
        if (dialog && dialog->isVisible())
            return fail(
                tr("Close \"%1\" before changing the flow units.").arg(dialog->windowTitle()));
    QString flushError;
    if (!mModelLayer->flushDataObjectRegistries(&flushError))
        return fail(flushError);

    // The dry run is what the report shows for Convert; Keep reports its own count.
    SWMMModelLayer::UnitsChangeReport report;
    const bool convert = choice == OptionChange::Convert;
    mModelLayer->changeFlowUnits(flowUnits, convert, true, &report);
    SWMMModelLayer::UnitsChangeReport applied;
    bool ok = mModelLayer->changeFlowUnits(flowUnits, convert, false, &applied);
    bool rewritten = false;
    if (!ok && !convert && applied.status == SWMM_ERR_BADPARAM && !applied.blocked) {
        // The engine keeps values only for a model it opened from an .inp (engine plan section 4):
        // write a snapshot with the option line changed and reopen it, as extension edits do.
        int cells = 0;
        if (flowUnitsSi(from) != flowUnitsSi(flowUnits) &&
            swmm_2d_cell_count(engine, &cells) == SWMM_OK && cells > 0)
            return fail(tr("Keep values on a model with a 2D mesh needs the model saved as an .inp "
                           "file first."));
        QString why;
        const QString path = openswmmvis::project::writeModelSnapshot(
            this, QStringLiteral("units_keep"), extensionSessionId().toString(QUuid::WithoutBraces),
            &why);
        if (path.isEmpty())
            return fail(why);
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            return fail(tr("Cannot read %1.").arg(path));
        QString text = QString::fromUtf8(file.readAll());
        file.close();
        static const QRegularExpression line(QStringLiteral("^(\\s*FLOW_UNITS\\s+)\\S+"),
                                             QRegularExpression::MultilineOption |
                                                 QRegularExpression::CaseInsensitiveOption);
        const auto match = line.match(text);
        if (!match.hasMatch())
            return fail(tr("The model snapshot has no FLOW_UNITS line."));
        text.replace(match.capturedStart(), match.capturedLength(),
                     match.captured(1) + flowUnitName(flowUnits));
        QSaveFile out(path);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Text) || out.write(text.toUtf8()) < 0 ||
            !out.commit())
            return fail(tr("Cannot write %1.").arg(path));
        SWMM_Engine reopened = SWMMModelLayer::openEngineForPath(path, &why);
        if (!reopened)
            return fail(why);
        mModelLayer->replaceEngineForEdit(reopened);
        emit mModelLayer->optionsChanged({QStringLiteral("FLOW_UNITS")});
        ok = rewritten = true;
    }
    if (!ok)
        return fail(applied.blocked
                        ? tr("The 2D mesh is stored in feet, so the project stays in US "
                             "units.")
                        : tr("The engine refused the change (code %1).").arg(applied.status));

    // Undo commands hold numbers in the old units: the change is an undo barrier (D3).
    if (mCanvas && mCanvas->undoStack())
        mCanvas->undoStack()->clear();

    // Results from an earlier run keep their units and are marked out of date (D9); a second
    // change keeps the first reason, which names the run's units.
    const QString stale =
        tr("The flow units changed from %1 to %2 after this run, so these results "
           "are out of date. Run the model again to update them.")
            .arg(flowUnitName(from), flowUnitName(flowUnits));
    for (OpenSWMMVisLayer *layer : mCanvas ? mCanvas->layers() : QList<OpenSWMMVisLayer *>{}) {
        if (auto *run = qobject_cast<SWMMResultsLayer *>(layer);
            run && run->staleReason().isEmpty())
            run->setStaleReason(stale);
        else if (auto *run2d = qobject_cast<SWMM2DResultsLayer *>(layer);
                 run2d && run2d->staleReason().isEmpty())
            run2d->setStaleReason(stale);
    }

    // The review report beside the model (plan section 2.3, CLAUDE.md section 4.1).
    const QDir dir(isUntitled() || modelFilePath().isEmpty()
                       ? QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
                             .filePath(QStringLiteral("unsaved/") +
                                       extensionSessionId().toString(QUuid::WithoutBraces))
                       : QFileInfo(modelFilePath()).absolutePath());
    dir.mkpath(QStringLiteral("."));
    const QString base = modelFilePath().isEmpty() ? QStringLiteral("model")
                                                   : QFileInfo(modelFilePath()).completeBaseName();
    QSaveFile reportFile(dir.filePath(base + QStringLiteral(".units_change.txt")));
    if (reportFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QStringList lines;
        lines << tr("Flow units changed from %1 to %2 (%3), %4.")
                     .arg(flowUnitName(from), flowUnitName(flowUnits),
                          convert ? tr("values converted") : tr("values kept"),
                          QDateTime::currentDateTime().toString(Qt::ISODate));
        if (rewritten)
            lines << tr("Keep values: the model was written with the new FLOW_UNITS line and "
                        "reopened.");
        else
            lines << tr("%1 values in %2 sections; %3 control rules; %4 items left for review.")
                         .arg(applied.valuesChanged)
                         .arg(applied.sectionsChanged)
                         .arg(applied.rulesChanged)
                         .arg(applied.reviewItems);
        lines << tr("Results from an earlier run keep the units of that run and are out of date.");
        if (!rewritten)
            lines << QString() << unitsChangeLines(convert ? report : applied);
        reportFile.write(lines.join('\n').toUtf8() + '\n');
        if (reportFile.commit())
            mLastUnitsChangeReport = reportFile.fileName();
    }
    setHasChanges(true);
    return true;
}

bool SWMMVisProjectWindow::requestOffsetModeChange(bool elevation, QWidget *dialogParent)
{
    if (!mModelLayer || !mModelLayer->engine() || elevation == mElevationOffsetMode)
        return false;
    // No links, nothing to convert: switch without a prompt, as EPA SWMM does.
    if (swmm_link_count(mModelLayer->engine()) <= 0)
        return applyOffsetModeChange(elevation, OptionChange::Convert);

    const auto keep = mModelLayer->previewLinkOffsetKeep(elevation);
    const QString to = elevation ? tr("elevations") : tr("depths");
    QStringList info;
    info
        << tr("<b>Convert offsets</b>: every pipe stays where it is; its %n offset(s) are shown as "
              "%1.",
              nullptr, keep.values)
               .arg(to);
    info << tr("<b>Keep values</b>: the numbers stay and are read as %1, so the pipes move.")
                .arg(to);
    if (keep.clamped > 0) {
        const QStringList first = keep.clampedLinks.mid(0, 5);
        info << tr("With Keep values, %n offset(s) fall below their node invert and are set to 0: "
                   "%1%2.",
                   nullptr, keep.clamped)
                    .arg(first.join(QStringLiteral(", ")), keep.clampedLinks.size() > first.size()
                                                               ? QStringLiteral(", …")
                                                               : QString());
    }
    info << tr("The undo history is cleared.");

    QMessageBox box(QMessageBox::Question, tr("Change Link Offsets"),
                    elevation ? tr("Switch link offsets from Depth to Elevation?")
                              : tr("Switch link offsets from Elevation to Depth?"),
                    QMessageBox::NoButton, dialogParent);
    box.setTextFormat(Qt::RichText);
    box.setInformativeText(info.join(QStringLiteral("<br><br>")));
    if (!keep.clampedLinks.isEmpty())
        box.setDetailedText(tr("Offsets set to 0 with Keep values:\n") +
                            keep.clampedLinks.join('\n'));
    auto *convertButton = box.addButton(tr("Convert offsets"), QMessageBox::AcceptRole);
    convertButton->setObjectName(QStringLiteral("offsetsConvertButton"));
    auto *keepButton = box.addButton(tr("Keep values"), QMessageBox::DestructiveRole);
    keepButton->setObjectName(QStringLiteral("offsetsKeepButton"));
    auto *cancelButton = box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(cancelButton);
    box.setEscapeButton(cancelButton);
    box.exec();
    const OptionChange choice = box.clickedButton() == convertButton ? OptionChange::Convert
                                : box.clickedButton() == keepButton  ? OptionChange::Keep
                                                                     : OptionChange::Cancel;
    return applyOffsetModeChange(elevation, choice);
}

bool SWMMVisProjectWindow::applyOffsetModeChange(bool elevation, OptionChange choice)
{
    if (choice == OptionChange::Cancel || !mModelLayer || !mModelLayer->engine() ||
        elevation == mElevationOffsetMode)
        return false;
    // The depth store holds the same pipes in both modes, so Convert is the option flip alone
    // and Keep reinterprets the numbers (SWMMModelLayer::convertLinkOffsets).
    setElevationOffsetMode(elevation);
    convertLinkOffsets(elevation, choice == OptionChange::Convert);
    if (mCanvas && mCanvas->undoStack())
        mCanvas->undoStack()->clear();
    emit mModelLayer->optionsChanged({QStringLiteral("LINK_OFFSETS")});
    return true;
}

namespace
{
// Joins the openswmm.load.* family, so QT_LOGGING_RULES="openswmm.load.*=true"
// turns these on. Gated because the [postZoom] sample walks EVERY scene item
// (167k on a large model) purely to report a count.
Q_LOGGING_CATEGORY(lcLoadWindow, "openswmm.load.window")

// Do the engine's 2D mesh and this layer's agree on size? Used by the save
// path to confirm that a layer flagged "no unsaved mesh edits" really is still
// in step with the engine before skipping the (very expensive) re-push. Counts
// are the same discriminator pushMeshEditsToEngine itself uses to decide
// whether an index-wise push is meaningful, and both calls are O(1).
/**
 * @param[in] engine Optional borrowed engine; null or count-read failure returns false.
 * @param[in] m Borrowed GUI mesh supplying only vertex and cell/triangle counts.
 * @return True if both engine counts equal vector sizes; does not compare coordinates,
 *   connectivity, quads, attributes or boundary labels. Constant-time heuristic used only with
 *   additional save ownership/dirty gates.
 */
bool engineMeshMatches(SWMM_Engine engine, const mesh::MeshResult &m)
{
    if (!engine)
        return false;
    int nv = 0, nt = 0;
    if (swmm_2d_vertex_count(engine, &nv) != 0)
        return false;
    if (swmm_2d_triangle_count(engine, &nt) != 0)
        return false;
    return nv == m.vertices.size() && nt == m.triangles.size();
}
} // namespace

bool SWMMVisProjectWindow::loadModel(QList<QString> &warnings, QList<QString> &errors)
{
    if (mAsyncLoadInProgress || mClosing || !mModelLayer) {
        errors.append(tr("Cannot replace the model while its project is opening or closing."));
        return false;
    }
    const quint64 generation = beginExtensionLoad();
    if (mExtensionRegistry && !generation) {
        errors.append(tr(
            "Cannot replace the model while its project is saving, closing, or locked by an edit/run."));
        return false;
    }
    bool ok = false;
    const QPointer<SWMMVisProjectWindow> owner(this);
    const QPointer<SWMMModelLayer> model(mModelLayer);
    const auto settle = qScopeGuard([owner, generation, &ok, &errors] {
        if (owner)
            owner->settleExtensionLoad(generation, ok, errors.join(QStringLiteral("; ")));
    });
    QString recoveryError, recoveryNotice;
    if (!ProjectSaveOutputs::recover(mModelLayer->modelFilePath(), &recoveryError,
                                     &recoveryNotice)) {
        errors.append(recoveryError);
        return false;
    }
    if (!recoveryNotice.isEmpty())
        warnings.append(recoveryNotice);
    if (!owner || owner->isClosing() || !model || owner->modelLayer() != model ||
        !model->loadModel(warnings, errors) || !owner || owner->isClosing() || !model ||
        owner->modelLayer() != model)
        return false;
    ok = owner->finishModelLoad(warnings, errors);
    return ok;
}

void SWMMVisProjectWindow::loadModelAsync(OpenProgressModel *progress)
{
    const auto refuse = [this](const QString &message) {
        QTimer::singleShot(0, this,
                           [this, message] { emit modelLoadFinished(false, {}, {message}); });
    };
    if (mAsyncLoadInProgress) {
        refuse(tr("This project is already opening a model."));
        return;
    }
    if (mClosing || !mModelLayer || mModelLayer->engine()) {
        refuse(tr("Open requires an available project with no model already loaded."));
        return;
    }
    const quint64 generation = beginExtensionLoad();
    if (mExtensionRegistry && !generation) {
        refuse(tr(
            "Open cannot start while its project is saving, closing, or locked by an edit/run."));
        return;
    }

    // The worker owns only its engine and plain result data. It never reads or
    // fills a QObject-owned layer, even while the layer is hidden.
    struct AsyncOpenOutcome {
        SWMM_Engine engine = nullptr;
        QString errorDetail, recoveryNotice;
        qint64 openMs = 0;
        ~AsyncOpenOutcome()
        {
            if (engine) {
                swmm_engine_close(engine);
                swmm_engine_destroy(engine);
            }
        }
    };
    auto outcome = std::make_shared<AsyncOpenOutcome>();
    auto invalidated = std::make_shared<std::atomic_bool>(false);
    const QString path = mModelLayer->modelFilePath();
    const quint64 revision = mModelLayer->editRevision();
    const QPointer<SWMMModelLayer> layer(mModelLayer);
    const QPointer<SWMMVisProjectWindow> self(this);
    const QPointer<OpenProgressModel> progressGuard(progress);
    const bool wasVisible = layer->isVisible();
    const auto workerHook = mAsyncLoadWorkerTestHook;
    mAsyncLoadInProgress = true;
    layer->setVisible(false);
    auto *watcher = new QFutureWatcher<void>(qApp);
    const auto invalidate = [invalidated] { invalidated->store(true); };
    connect(this, &SWMMVisProjectWindow::aboutToClose, watcher, invalidate);
    connect(this, &QObject::destroyed, watcher, invalidate);
    connect(layer, &SWMMModelLayer::modelFilePathChanged, watcher, invalidate);
    connect(layer, &SWMMModelLayer::engineAboutToClose, watcher, invalidate);
    connect(layer, &SWMMModelLayer::geometryChanged, watcher, invalidate);
    connect(layer, &QObject::destroyed, watcher, invalidate);
    connect(layer, &QObject::destroyed, this, [this, original = layer.data()] {
        if (mModelLayer == original)
            mModelLayer = nullptr;
    });
    connect(watcher, &QFutureWatcherBase::progressValueChanged, watcher,
            [self, layer, progressGuard, invalidated](int packed) {
                if (!self || self->isClosing() || !layer || !progressGuard || invalidated->load() ||
                    packed < 0)
                    return;
                const OpenStage stage = unpackLoadProgressStage(packed);
                progressGuard->setStage(stage, unpackLoadProgressPct(packed),
                                        OpenProgressModel::stageLabel(stage));
            });
    connect(
        watcher, &QFutureWatcherBase::finished, watcher,
        [watcher, self, layer, path, revision, generation, wasVisible, outcome, invalidated,
         progressGuard] {
            auto cleanup = qScopeGuard([watcher, self] {
                watcher->deleteLater();
                if (self)
                    self->mAsyncLoadInProgress = false;
            });
            try {
                watcher->future().waitForFinished();
            } catch (const std::exception &ex) {
                outcome->errorDetail =
                    QObject::tr("Model open failed: %1").arg(QString::fromUtf8(ex.what()));
            } catch (...) {
                outcome->errorDetail =
                    QObject::tr("Model open failed with an unexpected worker exception.");
            }
            if (!self || self->isClosing())
                return;
            QList<QString> warnings, errors;
            if (!outcome->recoveryNotice.isEmpty())
                warnings.append(outcome->recoveryNotice);
            const auto contextCurrent = [self, layer, path, revision, invalidated] {
                return self && !self->isClosing() && layer && self->mModelLayer == layer &&
                       !invalidated->load() && layer->modelFilePath() == path &&
                       layer->editRevision() == revision && !layer->engine();
            };
            bool ok = false;
            if (!contextCurrent()) {
                errors.append(
                    QObject::tr("Model open discarded because its project or model changed."));
            } else if (!outcome->errorDetail.isEmpty() || !outcome->engine) {
                errors.append(outcome->errorDetail.isEmpty()
                                  ? QObject::tr("Model open did not produce a usable engine.")
                                  : outcome->errorDetail);
            } else {
                SWMM_Engine opened = outcome->engine;
                try {
                    // This bounded safety correction deliberately performs SoA/cache
                    // preparation on the GUI thread. A detached data-transfer API is
                    // needed to move it back to a worker safely.
                    qint64 soaMs = 0, geomMs = 0;
                    if (progressGuard)
                        progressGuard->setStage(OpenStage::SoaCopy, 0,
                                                OpenProgressModel::stageLabel(OpenStage::SoaCopy));
                    if (!contextCurrent())
                        throw std::runtime_error("The model changed during open.");
                    layer->closeEngine(); // discard any prior failed, unadopted arrays
                    layer->buildFromEngine(opened, &soaMs, &geomMs);
                    if (progressGuard) {
                        progressGuard->finishStage(OpenStage::SoaCopy);
                        if (progressGuard)
                            progressGuard->finishStage(OpenStage::GeomCache);
                    }
                    if (!contextCurrent())
                        throw std::runtime_error("The model changed during open.");
                    // If an adoption callback closes/deletes the layer, ownership
                    // must leave the result before that callback frees the engine.
                    connect(layer, &SWMMModelLayer::engineAboutToClose, watcher, [layer, outcome] {
                        if (layer && layer->engine() == outcome->engine)
                            outcome->engine = nullptr;
                    });
                    ok = layer->adoptOpenEngine(opened, warnings, errors, outcome->openMs, soaMs,
                                                geomMs);
                    if (layer && layer->engine() == opened)
                        outcome->engine = nullptr;
                    if (ok && self && layer && !self->isClosing() && self->mModelLayer == layer &&
                        layer->engine() == opened && layer->modelFilePath() == path &&
                        layer->editRevision() == revision)
                        ok = self->finishModelLoad(warnings, errors);
                    else
                        ok = false;
                } catch (const std::exception &ex) {
                    ok = false;
                    errors.append(
                        QObject::tr("Model adoption failed: %1").arg(QString::fromUtf8(ex.what())));
                } catch (...) {
                    ok = false;
                    errors.append(
                        QObject::tr("Model adoption failed with an unexpected exception."));
                }
                // Adoption may have taken ownership before a later GUI exception.
                if (layer && layer->engine() == opened)
                    outcome->engine = nullptr;
                if (!ok && layer && !layer->engine())
                    layer->closeEngine();
            }
            if (!self || self->isClosing())
                return;
            if (!ok && layer && !layer->engine())
                layer->setVisible(wasVisible);
            if (!ok && errors.isEmpty())
                errors.append(QObject::tr("Model open was canceled."));
            // Allow a failure handler to repair/retry immediately.
            cleanup.dismiss();
            watcher->deleteLater();
            self->mAsyncLoadInProgress = false;
            self->settleExtensionLoad(generation, ok, errors.join(QStringLiteral("; ")));
            if (self && !self->isClosing())
                emit self->modelLoadFinished(ok, warnings, errors);
        });
    watcher->setFuture(QtConcurrent::run([path, outcome, invalidated,
                                          workerHook](QPromise<void> &promise) {
        promise.setProgressRange(0, packLoadProgress(OpenStage::EngineParse, 100));
        try {
            if (invalidated->load())
                return;
            promise.setProgressValue(packLoadProgress(OpenStage::EngineParse, 0));
            if (!ProjectSaveOutputs::recover(path, &outcome->errorDetail, &outcome->recoveryNotice))
                return;
            if (invalidated->load())
                return;
            outcome->engine =
                SWMMModelLayer::openEngineForPath(path, &outcome->errorDetail, &outcome->openMs);
            if (workerHook)
                workerHook();
            promise.setProgressValue(packLoadProgress(OpenStage::EngineParse, 100));
        } catch (const std::exception &ex) {
            outcome->errorDetail =
                QObject::tr("Model open failed: %1").arg(QString::fromUtf8(ex.what()));
        } catch (...) {
            outcome->errorDetail = QObject::tr("Model open failed with an unexpected exception.");
        }
    }));
}

bool SWMMVisProjectWindow::finishModelLoad(QList<QString> &warnings, QList<QString> &errors)
{
    const QPointer<SWMMVisProjectWindow> owner(this);
    const QPointer<SWMMModelLayer> model(mModelLayer);
    if (!model || mClosing)
        return false;
    const SWMM_Engine loadedEngine = model->engine();
    const QString loadedPath = model->modelFilePath();
    const quint64 loadedRevision = model->editRevision();
    const auto contextCurrent = [owner, model, loadedEngine, loadedPath, loadedRevision] {
        return owner && !owner->isClosing() && model && owner->modelLayer() == model &&
               model->engine() == loadedEngine && model->modelFilePath() == loadedPath &&
               model->editRevision() == loadedRevision;
    };
    {
        mHasChanges = false;
        updateWindowTitle();
        mModelLayer->setVisible(true);

        // Sync per-project options from the engine.
        if (mModelLayer->engine()) {
            mUnits->syncFromEngine(mModelLayer->engine());

            // Model-authored destinations also apply when no OSWP sidecar or
            // prior local settings exist. The run resolver uses this cache.
            QSettings ioSettings;
            const QString ioBase = QStringLiteral("SWMMVis/Project/%1/").arg(loadedPath);
            for (const auto& keys : {QPair{"IO_OUTPUT_PATH", "OutputFilePath"},
                                      QPair{"IO_REPORT_PATH", "ReportFilePath"},
                                      QPair{"IO_OUTPUT_WRITER", "OutputWriter"},
                                      QPair{"IO_REPORT_WRITER", "ReportWriter"}}) {
                const QString missing = QStringLiteral("__unset_io_option__");
                QString value = openswmmvis::readEngineString([&](char *b, int n) {
                    return swmm_options_get_ext(loadedEngine, keys.first, b, n);
                }, missing);
                if (value != missing)
                    ioSettings.setValue(ioBase + QLatin1String(keys.second),
                                        value == "BUILTIN" ? QString() : value);
            }

            char buf[32] = {};
            if (swmm_options_get(mModelLayer->engine(), "LINK_OFFSETS", buf, sizeof(buf)) == 0) {
                mElevationOffsetMode =
                    QString(buf).trimmed().compare("ELEVATION", Qt::CaseInsensitive) == 0;
            }
        }

        // ---- SelectionManager bridge (Phase 1.4) -----------------------------
        // The map layer carries a name-only selection set; the SelectionManager
        // is the cross-view bus typed by SWMMObjectRef. Bridge in both
        // directions, guarding re-entrancy with a small flag captured in the
        // lambda so a manager-driven set doesn't bounce back and re-set the
        // manager (and vice versa).
        auto *busy = new bool(false);
        connect(mSelectionManager, &SelectionManager::selectionChanged, this,
                [this, busy](const QSet<SWMMObjectRef> &current, const QSet<SWMMObjectRef> &,
                             const QSet<SWMMObjectRef> &) {
                    if (*busy)
                        return;
                    *busy = true;
                    // The bus is a set, but the layer's selection is ordered and
                    // Plot Profile starts at its first node: keep the pick order.
                    const QList<SWMMObjectRef> ordered =
                        SelectionOps::inPickOrder(mModelLayer, current);
                    // Typed hand-off: SWMM names are per-type namespaces, so
                    // each ref carries its kind into the layer — selecting a
                    // subcatchment in the Object Browser must not light up a
                    // same-named rain gage on the map.
                    QVector<SWMMModelLayer::SelectedElement> sel;
                    sel.reserve(ordered.size());
                    for (const SWMMObjectRef &r : ordered) {
                        quint8 kind = 0;
                        switch (r.objectType) {
                        case SWMMObjectRef::Node:
                            kind = SWMMModelLayer::kKindNode;
                            break;
                        case SWMMObjectRef::Link:
                            kind = SWMMModelLayer::kKindLink;
                            break;
                        case SWMMObjectRef::Subcatchment:
                            kind = SWMMModelLayer::kKindCatch;
                            break;
                        case SWMMObjectRef::RainGage:
                            kind = SWMMModelLayer::kKindGage;
                            break;
                        default:
                            continue;
                        }
                        sel.append({r.name, kind});
                    }
                    mModelLayer->setSelectedElements(sel);
                    *busy = false;
                });
        connect(mModelLayer, &SWMMModelLayer::selectionChanged, this,
                [this, busy](const QStringList &) {
                    if (*busy)
                        return;
                    *busy = true;
                    // Read the layer's TYPED selection rather than deriving a
                    // kind per name (objectTypeFor is a single-keyed hash that
                    // picks an arbitrary winner for names shared across kinds).
                    QSet<SWMMObjectRef> refs;
                    const auto &sel = mModelLayer->selectedElements();
                    refs.reserve(sel.size());
                    for (const auto &e : sel) {
                        if (e.kinds & SWMMModelLayer::kKindNode)
                            refs.insert({SWMMObjectRef::Node, e.name});
                        if (e.kinds & SWMMModelLayer::kKindLink)
                            refs.insert({SWMMObjectRef::Link, e.name});
                        if (e.kinds & SWMMModelLayer::kKindCatch)
                            refs.insert({SWMMObjectRef::Subcatchment, e.name});
                        if (e.kinds & SWMMModelLayer::kKindGage)
                            refs.insert({SWMMObjectRef::RainGage, e.name});
                    }
                    // The layer owns nodes, links, subcatchments and rain gages only: curves,
                    // time series and mesh refs selected in other panels stay selected.
                    for (const SWMMObjectRef &r : mSelectionManager->selection()) {
                        switch (r.objectType) {
                        case SWMMObjectRef::Node:
                        case SWMMObjectRef::Link:
                        case SWMMObjectRef::Subcatchment:
                        case SWMMObjectRef::RainGage:
                            break;
                        default:
                            refs.insert(r);
                        }
                    }
                    mSelectionManager->select(refs, SelectionManager::Replace);
                    *busy = false;
                });
        // Lifetime: `busy` lives as long as the window; lambdas hold the
        // pointer by value but they're destroyed with the window via
        // QObject parent ownership, so leak risk is bounded.
        connect(this, &QObject::destroyed, [busy]() { delete busy; });

        // Adopt the model's CRS. If the .inp didn't carry one, the layer
        // falls back to LOCAL_CS["Untitled"]. A valid CRS is required for
        // on-the-fly reprojection of basemaps and feature layers, so loop
        // the picker until the user chooses one. If they explicitly abort,
        // push a loader error and return false so the caller closes the
        // project window.
        if (!mCanvasCRSAdopted) {
            SpatialReferenceSystem *modelSRS = mModelLayer->srs();
            // Only prompt when the CRS is truly unknown ("Untitled (Local)").
            // Auto-generated local CRS ("Local (ft)" / "Local (m)") already
            // has correct units — no user intervention required.
            const bool isUntitledLocal =
                modelSRS && modelSRS->toAuthority() == QStringLiteral("Local") &&
                modelSRS->description() == QStringLiteral("Untitled (Local)");

            if (isUntitledLocal) {
                while (true) {
                    QPointer<CRSSelectionDialog> dlg = new CRSSelectionDialog(this);
                    const auto releaseDialog = qScopeGuard([dlg] {
                        if (dlg)
                            dlg->deleteLater();
                    });
                    dlg->setWindowTitle(tr("Coordinate Reference System"));
                    const int result = dlg->exec();
                    if (!contextCurrent() || !dlg) {
                        errors.append(QObject::tr(
                            "Project open canceled because its model or owner changed."));
                        return false;
                    }
                    if (result == QDialog::Accepted) {
                        if (SpatialReferenceSystem *picked = dlg->selectedSRS()) {
                            mModelLayer->setSRS(picked, true);
                            modelSRS = picked;
                            break;
                        }
                        // Accepted with no selection — treat as cancel.
                    }

                    QPointer<QMessageBox> mb = new QMessageBox(this);
                    const auto releaseMessage = qScopeGuard([mb] {
                        if (mb)
                            mb->deleteLater();
                    });
                    mb->setIcon(QMessageBox::Warning);
                    mb->setWindowTitle(tr("CRS Required"));
                    mb->setText(
                        tr("A coordinate reference system is required to open this SWMM model."));
                    mb->setInformativeText(
                        tr("Choose a CRS to continue, or abort opening the project."));
                    QPushButton *chooseBtn =
                        mb->addButton(tr("Choose CRS…"), QMessageBox::AcceptRole);
                    // Local-projected shortcut: matches the model's flow-unit
                    // system (ft vs. m) so 2D mesh generation has a usable
                    // linear unit without forcing the user through the picker.
                    const QString lenLabel =
                        (mUnits && mUnits->isSI()) ? QStringLiteral("m") : QStringLiteral("ft");
                    QPushButton *localBtn = mb->addButton(
                        tr("Use local projected (%1)").arg(lenLabel), QMessageBox::AcceptRole);
                    QPushButton *abortBtn =
                        mb->addButton(tr("Abort Open"), QMessageBox::RejectRole);
                    mb->setDefaultButton(chooseBtn);
                    mb->exec();
                    if (!contextCurrent() || !mb) {
                        errors.append(QObject::tr(
                            "Project open canceled because its model or owner changed."));
                        return false;
                    }
                    if (mb->clickedButton() == abortBtn) {
                        errors.append(tr("Project open canceled: no CRS selected."));
                        mModelLayer->setVisible(false);
                        return false;
                    }
                    if (mb->clickedButton() == localBtn) {
                        const QString mapUnits = (mUnits && mUnits->isSI())
                                                     ? QStringLiteral("METERS")
                                                     : QStringLiteral("FEET");
                        if (SpatialReferenceSystem *local =
                                SpatialReferenceSystem::localFromMapUnits(mapUnits)) {
                            mModelLayer->setSRS(local, true);
                            modelSRS = local;
                            break;
                        }
                    }
                    // else (Choose CRS…) loop back and re-open the picker.
                    Q_UNUSED(chooseBtn);
                }
            }

            if (modelSRS && !modelSRS->isGeographic()) {
                mCanvas->setCanvasSRS(new SpatialReferenceSystem(*modelSRS, mCanvas), true);
                mCanvasCRSAdopted = true;
            } else if (modelSRS && modelSRS->isGeographic()) {
                // Geographic model: keep the projected canvas CRS (Web
                // Mercator by default) so the layer→canvas reprojection
                // pipeline kicks in. Adopting EPSG:4326 here would render
                // Plate Carrée and squash the N-S axis by cos(center lat).
                mCanvasCRSAdopted = true;
            }
        }

        const MapExtent ext = mModelLayer->extent();
        const QString diag =
            QStringLiteral(
                "[loadModel] %1 | extent valid=%2 [%3,%4 -> %5,%6] | canvas %7x%8 | SRS=%9")
                .arg(QFileInfo(mModelLayer->modelFilePath()).fileName())
                .arg(ext.isValid() ? "yes" : "no")
                .arg(ext.xMin(), 0, 'g', 6)
                .arg(ext.yMin(), 0, 'g', 6)
                .arg(ext.xMax(), 0, 'g', 6)
                .arg(ext.yMax(), 0, 'g', 6)
                .arg(mCanvas->width())
                .arg(mCanvas->height())
                .arg(mCanvas->canvasSRS() ? mCanvas->canvasSRS()->toAuthority() : "none");
        qCDebug(lcLoadWindow).noquote() << diag;
        // Mirror to the in-app log so the user can see it without a terminal.
        if (auto *mw = window())
            QMetaObject::invokeMethod(mw, "onLogMessage", Qt::QueuedConnection,
                                      Q_ARG(QString, diag),
                                      Q_ARG(OpenSWMMVisLogMessage::LogMessageType,
                                            OpenSWMMVisLogMessage::LogMessageType::Information));

        // Review G-01 — the model's [LABELS] as a text layer whose edits are saved in the
        // model. Its coordinates are the model's, so it takes the model's CRS ...
        if (OpenSWMMVisAnnotationLayer *old =
                openswmmvis::layers::findModelLabelsLayer(mCanvas->layers())) {
            if (OpenSWMMVisLayer *taken = mCanvas->takeLayer(mCanvas->layers().indexOf(old), false))
                taken->deleteLater();
        }
        QStringList annotationWarnings;
        if (auto *labels =
                openswmmvis::layers::createModelLabelsLayer(*mModelLayer, &annotationWarnings)) {
            labels->setParent(mCanvas);
            if (SpatialReferenceSystem *modelSRS = mModelLayer->srs())
                labels->setSRS(new SpatialReferenceSystem(*modelSRS), true);
            mCanvas->addLayer(labels, false);
            openswmmvis::layers::bindModelLabels(labels, mModelLayer);
        }
        // ... and its [BACKDROP] image, placed at the section's DIMENSIONS.
        if (GISRasterLayer *old = openswmmvis::layers::findModelBackdropLayer(mCanvas->layers())) {
            if (OpenSWMMVisLayer *taken = mCanvas->takeLayer(mCanvas->layers().indexOf(old), false))
                taken->deleteLater();
        }
        if (GISRasterLayer *backdrop =
                openswmmvis::layers::createModelBackdropLayer(*mModelLayer, &annotationWarnings)) {
            backdrop->setParent(mCanvas);
            mCanvas->addLayer(backdrop, false);
        }
        warnings.append(annotationWarnings);
        // ... and keeps its saved profiles ([PROFILES]) on the links a rename moves.
        connect(mModelLayer, &SWMMModelLayer::objectRenamed, this,
                [model = QPointer<SWMMModelLayer>(mModelLayer)](const QString &from,
                                                                 const QString &to, int kind) {
                    if (model && (kind & SWMMModelLayer::kKindLink) &&
                        openswmmvis::project::renameProfileLink(model->engine(), from, to))
                        model->markEdited();
                });

        // Reliable "default = zoom to project extent" on load. The canvas may
        // still be 0×0 right after loadModel returns (the MDI subwindow hasn't
        // finished its show + resize cycle yet), so we self-reschedule until
        // the canvas has real dimensions. Capped at ~1 s of retries.
        // Zoom NOW when the canvas already has a size, and fall back to the
        // retry timer only when it does not. The timer used to be started
        // unconditionally, so every open — including a 16 ms model — sat on a
        // blank canvas for at least 50 ms before the network appeared, purely
        // waiting for a check that would have passed immediately.
        auto zoomNow = [this]() {
            mCanvas->zoomToFullExtent();
            // Force scene repopulation immediately rather than waiting for the
            // 50 ms Scene-channel debounce of the new invalidate() API — the
            // diagnostic below samples scene items 50 ms later so we'd race.
            // The legacy refreshLayerItems() entry is preserved precisely for
            // callers that need synchronous behavior; everything else should
            // go through MapCanvas::invalidate().
            mCanvas->refreshLayerItems();

            // Diagnostic only. Skipped entirely unless the category is on:
            // items().count() walks every item in the scene — 167,000 of them
            // on West Whiteland — and this used to run on every open, 50 ms
            // after the model was already on screen, to report a number.
            if (!lcLoadWindow().isDebugEnabled())
                return;
            QTimer::singleShot(50, mCanvas, [this, mw = window()]() {
                const MapExtent canvasExt = mCanvas->extent();
                const int sceneItems =
                    mCanvas->mapScene() ? mCanvas->mapScene()->items().count() : -1;
                const QString d2 =
                    QStringLiteral(
                        "[postZoom] canvas %1x%2 | extent [%3,%4 -> %5,%6] | scene items=%7")
                        .arg(mCanvas->width())
                        .arg(mCanvas->height())
                        .arg(canvasExt.xMin(), 0, 'g', 6)
                        .arg(canvasExt.yMin(), 0, 'g', 6)
                        .arg(canvasExt.xMax(), 0, 'g', 6)
                        .arg(canvasExt.yMax(), 0, 'g', 6)
                        .arg(sceneItems);
                qCDebug(lcLoadWindow).noquote() << d2;
                if (mw)
                    QMetaObject::invokeMethod(
                        mw, "onLogMessage", Qt::QueuedConnection, Q_ARG(QString, d2),
                        Q_ARG(OpenSWMMVisLogMessage::LogMessageType,
                              OpenSWMMVisLogMessage::LogMessageType::Information));
            });
        };

        if (mCanvas->width() > 0 && mCanvas->height() > 0) {
            zoomNow();
        } else {
            // Canvas not sized yet (the MDI subwindow has not finished its
            // show + resize cycle). Retry, capped at ~1 s as before.
            auto *attempt = new QTimer(mCanvas);
            attempt->setSingleShot(true);
            attempt->setInterval(50);
            auto *attemptCount = new int(0);
            QObject::connect(attempt, &QTimer::timeout, mCanvas,
                             [this, attempt, attemptCount, zoomNow]() {
                                 if (mCanvas->width() <= 0 || mCanvas->height() <= 0) {
                                     if (++*attemptCount < 20) { // ≤ 1 s total
                                         attempt->start();
                                         return;
                                     }
                                     delete attemptCount; // never sized — give up
                                     attempt->deleteLater();
                                     return;
                                 }
                                 delete attemptCount;
                                 attempt->deleteLater();
                                 zoomNow();
                             });
            attempt->start();
        }
    }
    // The history of a .gpkg project follows the file just opened.
    mScenarioService->setProjectPath(modelFilePath());
    mScenarioService->refresh();
    return true;
}

// ---------------------------------------------------------------------------
// Dirty state
// ---------------------------------------------------------------------------

bool SWMMVisProjectWindow::projectCrsIsProvisional() const
{
    if (!mModelLayer)
        return false;
    const SpatialReferenceSystem *srs = mModelLayer->srs();
    return !mModelLayer->crsAssigned() || !srs || srs->isLocal();
}

bool SWMMVisProjectWindow::assignProjectCrs(const SpatialReferenceSystem &srs, QString *errorOut)
{
    if (!mModelLayer || !mModelLayer->engine() || !mCanvas) {
        if (errorOut)
            *errorOut = tr("No model loaded.");
        return false;
    }
    const QString authority = srs.toAuthority();
    const QByteArray crs = (authority.isEmpty() || authority == QStringLiteral("Local"))
                               ? srs.toWkt().toUtf8()
                               : authority.toUtf8();
    if (swmm_spatial_set_crs(mModelLayer->engine(), crs.constData()) != SWMM_OK) {
        if (errorOut)
            *errorOut = tr("The model rejected the selected CRS.");
        return false;
    }
    // setSRS emits srsChanged, which marks the CRS as assigned.
    mModelLayer->setSRS(new SpatialReferenceSystem(srs, mModelLayer), true);
    mCanvas->setCanvasSRS(new SpatialReferenceSystem(srs, mCanvas), true);
    mModelLayer->reloadGeometry();
    mCanvas->invalidate(MapCanvas::Raster | MapCanvas::Scene, QStringLiteral("crs-assign"));
    mCanvas->zoomToFullExtent(false);
    setHasChanges(true);
    return true;
}

void SWMMVisProjectWindow::adoptReprojectedCrs(const SpatialReferenceSystem &srs)
{
    if (!mModelLayer)
        return;
    const QScopedValueRollback<bool> reprojecting(mModelReprojecting, true);
    mModelLayer->setSRS(new SpatialReferenceSystem(srs, mModelLayer), true);
}

void SWMMVisProjectWindow::followModelCrs(const SpatialReferenceSystem *srs)
{
    const auto previous = std::move(mFollowedCrs);
    mFollowedCrs = std::make_unique<SpatialReferenceSystem>(*srs);
    if (!previous || mModelReprojecting || !mCanvas)
        return;
    const auto layers = mCanvas->layers(); // a copy: setSRS() runs the canvas's listeners
    for (OpenSWMMVisLayer *layer : layers) {
        if (!qobject_cast<SWMM2DMeshLayer *>(layer) && !qobject_cast<SWMM2DResultsLayer *>(layer) &&
            !qobject_cast<openswmmvis::particles::ParticleTraceLayer *>(layer))
            continue;
        if (layer->srs() && layer->srs()->equals(*previous))
            layer->setSRS(new SpatialReferenceSystem(*srs, layer), true);
    }
}

void SWMMVisProjectWindow::setHasChanges(bool dirty)
{
    if (mHasChanges == dirty)
        return;
    mHasChanges = dirty;
    updateWindowTitle();
    updateExtensionSession();
    emit hasChangesChanged(dirty);
}

void SWMMVisProjectWindow::attachMeshLayer(SWMM2DMeshLayer *meshLayer, bool pristine)
{
    if (meshLayer)
        meshLayer->setInfiltrationModel(mModelLayer);
    if (!meshLayer)
        return;
    // MapCanvas does not own its layers; undo/deferred geometry can outlive
    // the window. Abandon this project's pending disk artifacts on teardown
    // even if an orphaned layer remains alive.
    connect(this, &QObject::destroyed, meshLayer,
            [meshLayer] { meshLayer->setGeneratedArtifacts({}); });
    // A layer parsed from the very file the engine opened already agrees with
    // the engine's in-memory mesh, so the save path can skip re-pushing it.
    // Every other origin (mesh generated or imported in-session) leaves the
    // engine holding the OLD mesh and must stay dirty — hence the default.
    if (pristine)
        meshLayer->setMeshEditsSaved();
    connect(meshLayer, &SWMM2DMeshLayer::activeMeshChanged, this,
            [this](bool) { setHasChanges(true); });
    // Per-element edits (vertex Z, edge BC/conveyance, cell Manning's n /
    // initial depth / tag) report through attributeChanged; bulk coupling
    // rewrites report through meshEditsChanged. Both are project data that
    // must reach the .inp, so both dirty the project — and both mean the
    // layer's mesh has diverged from the engine's, so both arm the re-push.
    connect(meshLayer, &SWMM2DMeshLayer::attributeChanged, this,
            [this, meshLayer](const QString &) {
                meshLayer->markMeshEdited();
                setHasChanges(true);
            });
    connect(meshLayer, &SWMM2DMeshLayer::meshEditsChanged, this, [this, meshLayer]() {
        meshLayer->markMeshEdited();
        setHasChanges(true);
    });
}

void SWMMVisProjectWindow::importMeshFileAsync(const QString &srcPath)
{
    const quint64 serial = ++mMeshImportSerial;
    auto fail = [this](const QString &msg) { emit meshImportFinished(false, msg, QString()); };
    if (mClosing || !canvas() || !mModelLayer || !mModelLayer->engine()) {
        fail(tr("Open a project first — a 2D mesh attaches to a model."));
        return;
    }
    const QFileInfo srcFi(srcPath);
    if (!srcFi.exists() || !srcFi.isFile()) {
        fail(tr("Mesh file not found: %1").arg(srcPath));
        return;
    }

    const QString sourcePath = srcFi.absoluteFilePath();
    const QPointer<SWMMModelLayer> ownerModel(mModelLayer);
    const QPointer<MapCanvas> ownerCanvas(canvas());
    const auto ownerEngine = mModelLayer->engine();
    const QString modelPath = mModelLayer->modelFilePath();
    const quint64 revision = mModelLayer->editRevision();
    const bool needsSaveAsRebase = mUntitled || modelPath.isEmpty();
    const auto cancelled = std::make_shared<std::atomic_bool>(false);
    auto *operation = new QObject(this);
    const QPointer<QObject> operationGuard(operation);
    bool launched = false;
    const auto cleanup = qScopeGuard([&] {
        if (!launched && operationGuard)
            delete operationGuard.data();
    });
    connect(operation, &QObject::destroyed, [cancelled] { cancelled->store(true); });
    const auto invalidate = [cancelled] { cancelled->store(true); };
    QList<QMetaObject::Connection> guards;
    guards << connect(this, &SWMMVisProjectWindow::aboutToClose, operation, invalidate)
           << connect(ownerModel.data(), &SWMMModelLayer::modelLoaded, operation, invalidate)
           << connect(ownerModel.data(), &SWMMModelLayer::modelEdited, operation, invalidate)
           << connect(ownerModel.data(), &SWMMModelLayer::attributeChanged, operation, invalidate)
           << connect(ownerModel.data(), &SWMMModelLayer::geometryChanged, operation, invalidate)
           << connect(ownerModel.data(), &SWMMModelLayer::optionsChanged, operation, invalidate)
           << connect(ownerModel.data(), &SWMMModelLayer::dataObjectsChanged, operation, invalidate)
           << connect(ownerModel.data(), &SWMMModelLayer::hydrographChanged, operation, invalidate)
           << connect(ownerModel.data(), &SWMMModelLayer::controlRulesChanged, operation,
                      invalidate)
           << connect(ownerModel.data(), &SWMMModelLayer::transectChanged, operation, invalidate)
           << connect(ownerModel.data(), &SWMMModelLayer::modelFilePathChanged, operation,
                      invalidate)
           << connect(ownerCanvas.data(), &MapCanvas::layerAdded, operation, invalidate)
           << connect(ownerCanvas.data(), &MapCanvas::layerRemoved, operation, invalidate);
    for (auto *layer : ownerCanvas->layers()) {
        guards << connect(layer, &OpenSWMMVisLayer::srsChanged, operation, invalidate)
               << connect(layer, &OpenSWMMVisLayer::extentChanged, operation, invalidate);
        if (auto *meshLayer = qobject_cast<SWMM2DMeshLayer *>(layer))
            guards << connect(meshLayer, &SWMM2DMeshLayer::attributeChanged, operation, invalidate)
                   << connect(meshLayer, &SWMM2DMeshLayer::meshEditsChanged, operation, invalidate)
                   << connect(meshLayer, &SWMM2DMeshLayer::activeMeshChanged, operation,
                              invalidate);
    }

    // Choose a logical destination only. Overwrite consent applies at Save;
    // neither a bad parse nor discarding the project may change that file.
    const QDir projectDir = QFileInfo(modelPath.isEmpty() ? sourcePath : modelPath).absoluteDir();
    QString meshPath = projectDir.absoluteFilePath(srcFi.fileName());
    bool requireAbsentDestination = meshPath != sourcePath;
    bool overwriteApproved = false;
    ProjectSaveOutputs::DestinationState promptDestination;
    const bool smsSource = mesh::Sms2dmReader::looksLikeSms2dm(sourcePath);
    if (smsSource && meshPath == sourcePath) {
        requireAbsentDestination = true;
        const QString base = srcFi.completeBaseName() + QStringLiteral("_imported");
        meshPath = projectDir.filePath(base + QStringLiteral(".2dm"));
        for (int n = 1; QFileInfo::exists(meshPath) || QFileInfo(meshPath).isSymLink(); ++n)
            meshPath = projectDir.filePath(QStringLiteral("%1_%2.2dm").arg(base).arg(n));
    } else if (meshPath != sourcePath &&
               (QFileInfo::exists(meshPath) || QFileInfo(meshPath).isSymLink())) {
        QString captureError;
        if (!ProjectSaveOutputs::captureDestination(meshPath, &promptDestination, &captureError)) {
            fail(captureError);
            return;
        }
        const QPointer<SWMMVisProjectWindow> self(this);
        auto *box = new QMessageBox(
            QMessageBox::Question, tr("Import 2D Mesh"),
            tr("The project folder already contains a file named %1.").arg(srcFi.fileName()),
            QMessageBox::NoButton, this);
        const QPointer<QMessageBox> boxGuard(box);
        box->setInformativeText(tr("Replace it when the project is saved, or keep both?"));
        QPushButton *overwrite = box->addButton(tr("Overwrite"), QMessageBox::DestructiveRole);
        QPushButton *keepBoth = box->addButton(tr("Keep Both"), QMessageBox::AcceptRole);
        box->addButton(QMessageBox::Cancel);
        box->setDefaultButton(keepBoth);
        box->exec();
        if (!self || !boxGuard)
            return;
        QAbstractButton *clicked = box->clickedButton();
        box->deleteLater();
        if (clicked == keepBoth) {
            const QString base = srcFi.completeBaseName();
            const QString ext = srcFi.suffix();
            int n = 1;
            do {
                meshPath =
                    projectDir.filePath(QStringLiteral("%1_%2.%3").arg(base).arg(n++).arg(ext));
            } while (QFileInfo::exists(meshPath) || QFileInfo(meshPath).isSymLink());
        } else if (clicked != overwrite) {
            fail(tr("2D mesh import canceled."));
            return;
        } else {
            requireAbsentDestination = false;
            overwriteApproved = true;
        }
    }

    ProjectSaveOutputs::DestinationState approvedDestination;
    QString destinationError;
    if (!ProjectSaveOutputs::captureDestination(meshPath, &approvedDestination,
                                                &destinationError)) {
        fail(destinationError);
        return;
    }
    if (requireAbsentDestination && approvedDestination.fingerprint != QStringLiteral("absent")) {
        fail(tr("The import destination appeared while choosing a name: %1. Import again.")
                 .arg(meshPath));
        return;
    }
    if (overwriteApproved && (approvedDestination.resolvedPath != promptDestination.resolvedPath ||
                              approvedDestination.fingerprint != promptDestination.fingerprint)) {
        fail(tr("The import destination changed while confirming replacement: %1. Import again.")
                 .arg(meshPath));
        return;
    }

    struct ImportOutcome {
        mesh::InpMeshReadResult read;
        std::shared_ptr<GeneratedMeshArtifacts> artifacts;
        QString errorMsg;
    };
    auto *watcher = new QFutureWatcher<ImportOutcome>(operation);
    connect(
        watcher, &QFutureWatcherBase::finished, operation,
        [this, watcher, operation, guards, cancelled, serial, ownerModel, ownerCanvas, ownerEngine,
         modelPath, revision, meshPath, needsSaveAsRebase]() {
            ImportOutcome out;
            try {
                auto future = watcher->future();
                out = future.takeResult();
            } catch (const std::exception &e) {
                out.errorMsg =
                    tr("Reading the 2D mesh failed: %1").arg(QString::fromUtf8(e.what()));
            } catch (...) {
                out.errorMsg = tr("Reading the 2D mesh failed.");
            }
            for (const auto &connection : guards)
                disconnect(connection);
            operation->deleteLater();
            const bool current = !cancelled->load() && !mClosing && serial == mMeshImportSerial &&
                                 ownerModel && ownerCanvas && mModelLayer == ownerModel &&
                                 canvas() == ownerCanvas && ownerModel->engine() == ownerEngine &&
                                 ownerModel->modelFilePath() == modelPath &&
                                 ownerModel->editRevision() == revision;
            if (!current) {
                emit meshImportFinished(
                    false,
                    tr("2D mesh import discarded because the project changed, closed, or a newer import started."),
                    QString());
                return;
            }
            if (!out.read.hasMesh || !out.artifacts) {
                emit meshImportFinished(false, out.errorMsg, QString());
                return;
            }

            // No QObject crosses the worker boundary. The future owns only data
            // and private files, so an abandoned result releases its whole job.
            std::unique_ptr<SWMM2DMeshLayer> prepared;
            try {
                prepared = std::make_unique<SWMM2DMeshLayer>(std::move(out.read.mesh), meshPath,
                                                             nullptr, /*deferHeavyGeometry=*/true);
                prepared->setExternalMesh(true);
                prepared->setMeshUnitsSI(mesh::unitsHeaderIsSI(out.read.unitsHeader));
                prepared->setOwnsGeneratedTopology(true);
                prepared->setPreservesImportedSections(true);
                prepared->setImportNeedsSaveAsRebase(needsSaveAsRebase);
                prepared->setGeneratedArtifacts(std::move(out.artifacts));
                prepared->setActiveMesh(true);
                prepared->setName(QFileInfo(meshPath).fileName());
                if (out.read.edgeBCs.size() == mesh::edgeSlotCount(prepared->triangleCount()))
                    prepared->edgeBCsMutable() = std::move(out.read.edgeBCs);
                if (ownerModel->srs())
                    prepared->setSRS(new SpatialReferenceSystem(*ownerModel->srs(), prepared.get()),
                                     true);
            } catch (const std::exception &e) {
                emit meshImportFinished(
                    false,
                    tr("Preparing the imported mesh failed: %1").arg(QString::fromUtf8(e.what())),
                    QString());
                return;
            } catch (...) {
                emit meshImportFinished(false, tr("Preparing the imported mesh failed."),
                                        QString());
                return;
            }
            auto *meshLayer = prepared.get();

            QList<SWMM2DMeshLayer *> stale;
            for (OpenSWMMVisLayer *layer : canvas()->layers()) {
                auto *mesh = qobject_cast<SWMM2DMeshLayer *>(layer);
                if (!mesh)
                    continue;
                mesh->setActiveMesh(false);
                if (!mesh->sourcePath().isEmpty() &&
                    QFileInfo(mesh->sourcePath()).absoluteFilePath() == meshPath)
                    stale.append(mesh);
            }
            for (auto *mesh : stale) {
                const int index = canvas()->layers().indexOf(mesh);
                if (index >= 0)
                    if (auto *taken = canvas()->takeLayer(index, false))
                        taken->deleteLater();
            }
            canvas()->addLayer(meshLayer, true);
            prepared.release();
            attachMeshLayer(meshLayer);
            meshLayer->finishSceneGeometryAsync();
            setHasChanges(true);

            QString message =
                tr("Imported 2D mesh %1: %2 vertices, %3 cells. Files will be published when the project is saved.")
                    .arg(QFileInfo(meshPath).fileName())
                    .arg(meshLayer->vertexCount())
                    .arg(meshLayer->triangleCount());
            if (!out.read.warning.isEmpty())
                message += QStringLiteral(" ") + out.read.warning;
            emit meshImportFinished(true, message, meshPath);
        });

    launched = true;
    watcher->setFuture(QtConcurrent::run([sourcePath, meshPath, modelPath, cancelled,
                                          approvedDestination]() -> ImportOutcome {
        ImportOutcome out;
        const auto isCancelled = [cancelled] { return cancelled->load(); };
        const auto error = [](const char *message) {
            return QCoreApplication::translate("SWMMVisProjectWindow", message);
        };
        if (isCancelled()) {
            out.errorMsg = error("2D mesh import canceled.");
            return out;
        }
        // A pathless project has no writable project directory yet. Never
        // require write access beside the user's source dataset just to import.
        const QString stagingOwner =
            modelPath.isEmpty()
                ? QDir(QDir::tempPath()).filePath(QStringLiteral("openswmm-untitled.inp"))
                : modelPath;
        auto artifacts = GeneratedMeshArtifacts::create(stagingOwner, &out.errorMsg);
        if (!artifacts)
            return out;
        const QString snapshot = artifacts->reserve(meshPath, QStringLiteral("import.2dm"),
                                                    &out.errorMsg, ProjectSaveOutputs::Mesh);
        if (snapshot.isEmpty())
            return out;
        const auto &reservedDestination = artifacts->entries().last().destination;
        if (reservedDestination.resolvedPath != approvedDestination.resolvedPath ||
            reservedDestination.fingerprint != approvedDestination.fingerprint) {
            out.errorMsg =
                error("The import destination changed before preparation: %1. Import again.")
                    .arg(meshPath);
            return out;
        }
        if (!artifacts->copySource(sourcePath, snapshot, &out.errorMsg, isCancelled))
            return out;
        const bool sms = mesh::Sms2dmReader::looksLikeSms2dm(snapshot);
        if (sms) {
            if (sourcePath == meshPath) {
                out.errorMsg =
                    error("The source format changed during import. Import the SMS mesh again.");
                return out;
            }
            QStringList smsWarnings;
            auto mesh = mesh::Sms2dmReader::read(snapshot, false, &smsWarnings);
            if (!mesh.ok) {
                out.errorMsg = mesh.errorMsg;
                return out;
            }
            out.read.warning =
                error("SMS 2DM mesh converted to SWMMVis format (%1 triangles, %2 quads).")
                    .arg(mesh.triangles.size() - mesh.quadCount())
                    .arg(mesh.quadCount());
            if (!smsWarnings.isEmpty()) out.read.warning += QStringLiteral("\n") + smsWarnings.join(QStringLiteral("\n"));
            QSaveFile converted(snapshot);
            converted.setDirectWriteFallback(false);
            const QByteArray text =
                mesh::InpMeshWriter::buildSectionText(mesh, mesh::CouplingMap{}, 0.035).toUtf8();
            if (!converted.open(QIODevice::WriteOnly) || converted.write(text) != text.size() ||
                !converted.flush() || !converted.commit()) {
                out.errorMsg = error("Could not prepare the converted mesh snapshot: %1")
                                   .arg(converted.errorString());
                return out;
            }
            out.read.mesh = std::move(mesh);
            out.read.hasMesh = true;
            out.read.edgeBCs.resize(mesh::edgeSlotCount(out.read.mesh.triangles.size()));
        } else {
            // These known file directives cannot travel with a standalone
            // snapshot: relative paths would gain a different base directory.
            QFile input(snapshot);
            if (!input.open(QIODevice::ReadOnly | QIODevice::Text)) {
                out.errorMsg =
                    error("Could not read the mesh snapshot: %1").arg(input.errorString());
                return out;
            }
            QString section;
            QTextStream inputText(&input);
            while (!inputText.atEnd()) {
                const QString line = inputText.readLine().section(';', 0, 0).trimmed();
                if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']')))
                    section = QLatin1Char('[') + line.mid(1, line.size() - 2).trimmed().toUpper() +
                              QLatin1Char(']');
                const QString keyword = line.simplified()
                                            .section(QLatin1Char(' '), 0, 0)
                                            .remove(QLatin1Char('"'))
                                            .remove(QLatin1Char('\''))
                                            .toUpper();
                const bool qualityFile = keyword == QStringLiteral("FILE") &&
                                         (section == QStringLiteral("[GW_INITIAL_QUALITY]") ||
                                          section == QStringLiteral("[INITIAL_QUALITY]") ||
                                          section == QStringLiteral("[2D_INITIAL_QUALITY]"));
                const bool outputFile = section == QStringLiteral("[2D_OPTIONS]") &&
                                        keyword == QStringLiteral("OUTPUT_FILE");
                if (section == QStringLiteral("[2D_MESH_FILE]") || qualityFile || outputFile) {
                    out.errorMsg =
                        error(
                            "Cannot import %1 with a nested file reference. Import a standalone mesh with inline data and configure file dependencies in the project.")
                            .arg(section + (line.startsWith(QLatin1Char('['))
                                                ? QString()
                                                : QStringLiteral(" ") + keyword));
                    return out;
                }
            }
            if (inputText.status() != QTextStream::Ok || input.error() != QFileDevice::NoError) {
                out.errorMsg =
                    error("Could not read the mesh snapshot: %1").arg(input.errorString());
                return out;
            }
            input.close();
            out.read = mesh::InpMeshReader::read(snapshot);
        }
        if (!out.read.hasMesh) {
            out.errorMsg = out.read.errorMsg.isEmpty()
                               ? error("%1 does not contain a SWMMVis 2D mesh.")
                                     .arg(QFileInfo(sourcePath).fileName())
                               : out.read.errorMsg;
            return out;
        }
        if (isCancelled()) {
            out.errorMsg = error("2D mesh import canceled.");
            return out;
        }
        artifacts->protectInput(sourcePath,
                                !sms && sourcePath == meshPath ? ProjectSaveOutputs::Mesh : -1);
        if (!artifacts->seal(&out.errorMsg))
            return out;
        out.artifacts = std::move(artifacts);
        return out;
    }));
}

void SWMMVisProjectWindow::setEditSessionActive(bool active)
{
    if (mEditSessionActive == active)
        return;
    mEditSessionActive = active;
    emit editSessionChanged(active);
}

void SWMMVisProjectWindow::updateWindowTitle()
{
    // Untitled wins over modelFilePath — even when an untitled window is
    // backed by a temp .inp, surfacing the temp filename to the user is
    // confusing. The window stays "Untitled" until Save As replaces it.
    QString base = (mUntitled || !mModelLayer || mModelLayer->modelFilePath().isEmpty())
                       ? QStringLiteral("Untitled")
                       : QFileInfo(mModelLayer->modelFilePath()).baseName();
    setWindowTitle(mHasChanges ? (base + QStringLiteral(" *")) : base);
}

QString SWMMVisProjectWindow::modelFilePath() const
{
    // Untitled windows are backed by a temp .inp; surfacing that path would be
    // as confusing as surfacing its name, which updateWindowTitle() already
    // refuses to do.
    if (mUntitled || !mModelLayer)
        return {};
    return mModelLayer->modelFilePath();
}

void SWMMVisProjectWindow::markUntitled()
{
    mUntitled = true;
    updateWindowTitle();
}

bool SWMMVisProjectWindow::initializeBlankModel(const SWMMModelLayer::NewProjectSpec &spec,
                                                QList<QString> &warnings, QList<QString> &errors)
{
    if (!mModelLayer || mAsyncLoadInProgress || mClosing) {
        errors.append(
            tr("No available model layer to initialize, or the project is opening or closing."));
        return false;
    }
    const quint64 generation = beginExtensionLoad();
    if (mExtensionRegistry && !generation) {
        errors.append(tr(
            "Cannot initialize the model while its project is saving, closing, or locked by an edit/run."));
        return false;
    }
    bool ok = false;
    const QPointer<SWMMVisProjectWindow> owner(this);
    const QPointer<SWMMModelLayer> model(mModelLayer);
    const auto settle = qScopeGuard([owner, generation, &ok, &errors] {
        if (owner)
            owner->settleExtensionLoad(generation, ok, errors.join(QStringLiteral("; ")));
    });
    if (!model->adoptNewEngine(spec, warnings, errors) || !owner || owner->isClosing() || !model ||
        owner->modelLayer() != model)
        return false;
    ok = owner->finishModelLoad(warnings, errors);
    return ok;
}

// ---------------------------------------------------------------------------
// Save / Save As
// ---------------------------------------------------------------------------

void SWMMVisProjectWindow::showRoofDelivery(QStringList names)
{
    if (!mModelLayer || !mModelLayer->engine() || names.isEmpty())
        return;
    // One subcatchment of a larger selection stands for the whole selection: Properties edits
    // them together and names only the first.
    if (names.size() == 1 && mSelectionManager) {
        QStringList selected;
        for (const SWMMObjectRef &ref : mSelectionManager->selection())
            if (ref.objectType == SWMMObjectRef::Subcatchment)
                selected << ref.name;
        if (selected.contains(names.first())) {
            selected.sort();
            names = selected;
        }
    }
    SWMM2DMeshLayer *mesh = nullptr;
    for (auto *layer : mCanvas->layers())
        if (auto *candidate = qobject_cast<SWMM2DMeshLayer *>(layer);
            candidate && (!mesh || candidate->isActiveMesh()))
            mesh = candidate;
    delete mRoofDelivery; // one at a time, over the subcatchments just asked for
    mRoofDelivery =
        new openswmmvis::ui::RoofDeliveryDialog(mModelLayer, mesh, mSelectionManager, names, this);
    mRoofDelivery->setAttribute(Qt::WA_DeleteOnClose);
    mRoofDelivery->show();
}

bool SWMMVisProjectWindow::save(QString *errorOut)
{
    if (!mModelLayer || mModelLayer->modelFilePath().isEmpty() || mUntitled) {
        QString localError;
        if (!errorOut)
            errorOut = &localError;
        errorOut->clear();
        const QPointer<SWMMVisProjectWindow> owner(this);
        openswmmvis::ExtensionSaveOperation operation(
            mExtensionRegistry.data(), {extensionSessionId()}, OpenSWMM::Sdk::SaveKind::Project, {},
            errorOut, false);
        if (!operation.valid() || !owner)
            return false;
        // Untitled projects don't have a real path yet — fall through to
        // Save As. The main window routes pathless/untitled projects to
        // that dialog before calling save().
        if (errorOut)
            *errorOut = tr("No file path set; use Save As.");
        return false;
    }
    return saveAs(mModelLayer->modelFilePath(), errorOut);
}

namespace
{
// A Save As copy needs a published external mesh file on disk. Pending
// generated or imported output is placed by its own artifacts instead.
bool copyableMeshFile(const SWMM2DMeshLayer *ml)
{
    return ml && ml->isExternalMesh() &&
           (!ml->generatedArtifacts() || ml->generatedArtifacts()->isPublished()) &&
           QFileInfo(ml->sourcePath()).isFile();
}

// The mesh saveAs writes (the active layer, or an unflagged sole layer) when
// Save As can copy it; null otherwise.
SWMM2DMeshLayer *copyableSaveMesh(MapCanvas *canvas)
{
    SWMM2DMeshLayer *active = nullptr, *sole = nullptr;
    int count = 0;
    if (canvas) {
        for (OpenSWMMVisLayer *l : canvas->layers()) {
            auto *ml = qobject_cast<SWMM2DMeshLayer *>(l);
            if (!ml)
                continue;
            ++count;
            sole = ml;
            if (ml->isActiveMesh()) {
                if (active)
                    return nullptr;
                active = ml;
            }
        }
    }
    SWMM2DMeshLayer *chosen = active ? active : (count == 1 ? sole : nullptr);
    return copyableMeshFile(chosen) ? chosen : nullptr;
}
} // namespace

QString SWMMVisProjectWindow::externalMeshPathForSaveAs() const
{
    const SWMM2DMeshLayer *ml = copyableSaveMesh(canvas());
    return ml ? QFileInfo(ml->sourcePath()).absoluteFilePath() : QString();
}

bool SWMMVisProjectWindow::externalMeshHasUnsavedEdits() const
{
    const SWMM2DMeshLayer *ml = copyableSaveMesh(canvas());
    return ml && ml->hasUnsavedMeshEdits();
}

bool SWMMVisProjectWindow::saveAs(const QString &newPath, QString *errorOut, bool copyExternalMesh)
{
    emit aboutToSave();
    QString localError;
    if (!errorOut)
        errorOut = &localError;
    errorOut->clear();
    const QPointer<SWMMVisProjectWindow> owner(this);
    const QPointer<openswmmvis::ExtensionStateRegistry> stateRegistry(mExtensionRegistry);
    const QUuid sessionId = extensionSessionId();
    openswmmvis::ExtensionSaveOperation operation(stateRegistry.data(), {sessionId},
                                                  OpenSWMM::Sdk::SaveKind::Project, newPath,
                                                  errorOut, false);
    if (!operation.valid())
        return false;
    if (!owner || owner->isClosing() || !stateRegistry ||
        !stateRegistry->isCurrent(sessionId, owner.data())) {
        *errorOut = tr("The project changed or closed during save-state collection.");
        return false;
    }
    if (!mModelLayer || !mModelLayer->engine()) {
        if (errorOut)
            *errorOut = tr("No model loaded.");
        return false;
    }

    if (errorOut)
        errorOut->clear();
    if (!corridorRecipeLoadError().isEmpty()) {
        if (errorOut)
            *errorOut =
                tr("The mesh corridor recipe could not be loaded: %1 "
                   "Restore a supported recipe or explicitly regenerate its replacement before saving.")
                    .arg(corridorRecipeLoadError());
        setHasChanges(true);
        return false;
    }
    mLastSaveWarnings.clear();
    ProjectSaveOutputs saveOutputs;
    // The GIS recipe remains after generated artifacts are released and after
    // reopening a project. Every Save must protect its original dependencies.
    for (const auto &source : corridorSources()) {
        saveOutputs.protect(source.path, -1);
        for (const auto &file : source.sourceFiles)
            saveOutputs.protect(file, -1);
    }
    bool modelWriteStarted = false;
    const auto failSave = [&](const QString &operation, const QString &path,
                              const QString &reason) {
        QString message = tr("Could not %1 at %2: %3.").arg(operation, path, reason);
        if (modelWriteStarted || saveOutputs.recoveryRequired())
            message += tr(" Model files may already have been updated.");
        message += tr(" The project remains unsaved. Keep it open, correct the problem, "
                      "and retry Save.");
        if (errorOut)
            *errorOut = message;
        qWarning().noquote() << message;
        setHasChanges(true);
        return false;
    };

    // Save-path perf breakdown — QT_LOGGING_RULES="openswmm.save.perf=true".
    // `stage` is restarted at every boundary; `total` runs for the whole call.
    // dmReads/dmWrites count full-file passes over the external .2dm sidecar,
    // so the write amplification is measured rather than asserted.
    QElapsedTimer total, stage;
    total.start();
    stage.start();
    qint64 meshSyncMs = 0, meshReadMs = 0, engineWriteMs = 0;
    qint64 meshPatchMs = 0, meshRefMs = 0, inlinePatchMs = 0, oswpMs = 0, validationMs = 0;
    int dmReads = 0, dmWrites = 0;

    // AA-3.3 — pick the writer plugin by matching the path's extension
    // against FileFilterRegistry's InputRead entries (built-in `.inp`
    // writer + any plugin-supplied writers like GeoPackage).  Empty
    // pluginId == built-in `.inp` writer, so an unmatched extension
    // falls through to legacy behavior without a separate code path.
    auto pluginIdForExt = [](const QString &ext) -> QString {
        auto *registry = openswmmvis::FileFilterRegistry::instance();
        for (const auto &entry : registry->entriesFor(openswmmvis::FilterKind::InputRead)) {
            if (!entry.canWrite || !entry.enabled)
                continue;
            for (const QString &pat : entry.patterns) {
                QString patExt = pat;
                if (patExt.startsWith(QStringLiteral("*.")))
                    patExt = patExt.mid(2);
                // The engine's own .inp plugin is writable, but it is the
                // built-in writer: return the empty id so Save takes the
                // staged path (swmm_model_write_staged), not the plugin path.
                if (QString::compare(patExt, ext, Qt::CaseInsensitive) == 0)
                    return openswmmvis::FileFilterRegistry::isBuiltinPlugin(entry.pluginId)
                               ? QString()
                               : entry.pluginId;
            }
        }
        return {};
    };

    const QString pluginId = pluginIdForExt(QFileInfo(newPath).suffix());
    // A GeoPackage or HDF5 container is written from the complete .inp this Save prepares and
    // validates, so it holds everything an .inp save does: generated meshes, mesh and
    // infiltration edits, and the project settings.
    const bool container = !pluginId.isEmpty() &&
                           pluginId == QLatin1String(openswmmvis::engineInputPluginFor(newPath));
    const bool stagedSave = pluginId.isEmpty() || container;

    // One model has one simulation mesh. Resolve ownership before any
    // engine mutation or file write; a sidecar stores display state only,
    // so it cannot preserve edits on a second, inactive mesh.
    QVector<SWMM2DMeshLayer *> meshLayers;
    SWMM2DMeshLayer *chosenMesh = nullptr;
    if (canvas()) {
        for (OpenSWMMVisLayer *l : canvas()->layers()) {
            auto *ml = qobject_cast<SWMM2DMeshLayer *>(l);
            if (!ml)
                continue;
            meshLayers.append(ml);
            if (ml->isActiveMesh()) {
                if (chosenMesh)
                    return failSave(tr("choose the active mesh"), newPath,
                                    tr("more than one mesh is active; select one mesh "
                                       "in the mesh editing toolbar and retry"));
                chosenMesh = ml;
            }
        }
    }
    // Older inline projects may not carry an active flag. A sole layer is
    // unambiguous; multiple unflagged layers must never depend on draw order.
    if (!chosenMesh && meshLayers.size() == 1)
        chosenMesh = meshLayers.front();
    if (!chosenMesh && !meshLayers.isEmpty())
        return failSave(tr("choose the active mesh"), newPath,
                        tr("select one mesh in the mesh editing toolbar and retry"));
    for (auto *ml : meshLayers) {
        if (ml != chosenMesh && ml->hasUnsavedMeshEdits())
            return failSave(tr("save edits to an inactive mesh"), ml->sourcePath(),
                            tr("%1 has unsaved mesh edits. Project Save currently "
                               "supports one edited mesh at a time; it cannot preserve "
                               "edits on inactive meshes. Keep this project open to "
                               "retain those edits")
                                .arg(ml->name()));
    }

    // A subcatchment without an outlet, or a delivery to 2D cells the engine does not support,
    // would be written to a file that does not open again.
    if (mModelLayer) {
        const auto checks = openswmmvis::roof::checkOutlets(
            mModelLayer->engine(), chosenMesh ? &chosenMesh->mesh() : nullptr);
        if (!checks.errors.isEmpty()) {
            *errorOut = tr("The model was not saved, because it would not open again.\n\n%1\n\n"
                           "The project stays open with your changes. Correct this and save again.")
                            .arg(checks.errors.join(QStringLiteral("\n")));
            setHasChanges(true);
            return false;
        }
        mLastSaveWarnings.append(checks.warnings);
    }

    // An imported mesh owns an immutable source snapshot until its first Save.
    // An untitled project has no final directory yet; bind that destination
    // here, without changing its draft identity if any part of Save fails.
    const GeneratedMeshArtifacts::Entry *pendingImportedMesh = nullptr;
    if (chosenMesh && chosenMesh->generatedArtifacts() &&
        !chosenMesh->generatedArtifacts()->isPublished()) {
        for (const auto &entry : chosenMesh->generatedArtifacts()->entries())
            if (entry.role == ProjectSaveOutputs::Mesh &&
                chosenMesh->generatedArtifacts()->isPendingEntry(entry))
                pendingImportedMesh = &entry;
    }
    GeneratedMeshArtifacts::Entry rebasedImport;
    const GeneratedMeshArtifacts::Entry *importDestinationOverride = nullptr;
    const QString originalMeshPath = chosenMesh ? chosenMesh->sourcePath() : QString();
    const QPointer<SWMM2DMeshLayer> guardedChosenMesh(chosenMesh);
    bool saveSucceeded = false;
    QString meshCopySource; // nonempty while this Save As writes a mesh copy
    const auto restoreImportPath =
        qScopeGuard([&saveSucceeded, &importDestinationOverride, &meshCopySource, guardedChosenMesh,
                     originalMeshPath] {
            if (!saveSucceeded && (importDestinationOverride || !meshCopySource.isEmpty()) &&
                guardedChosenMesh)
                guardedChosenMesh->setSourcePath(originalMeshPath);
        });
    // A container holds the mesh itself, so an import needs no file destination there.
    if (pendingImportedMesh && chosenMesh->importNeedsSaveAsRebase() && !container) {
        const QFileInfo original(originalMeshPath);
        const QDir destinationDirectory = QFileInfo(newPath).absoluteDir();
        const QString suffix =
            original.suffix().isEmpty() ? QStringLiteral("2dm") : original.suffix();
        QString candidate =
            destinationDirectory.filePath(original.completeBaseName() + QLatin1Char('.') + suffix);
        int index = 1;
        while (QFileInfo::exists(candidate) || QFileInfo(candidate).isSymLink())
            candidate = destinationDirectory.filePath(QStringLiteral("%1_%2.%3")
                                                          .arg(original.completeBaseName())
                                                          .arg(index++)
                                                          .arg(suffix));
        rebasedImport = *pendingImportedMesh;
        rebasedImport.finalPath = candidate;
        if (!ProjectSaveOutputs::captureDestination(candidate, &rebasedImport.destination,
                                                    errorOut))
            return failSave(tr("prepare the imported mesh destination"), candidate,
                            errorOut ? *errorOut : tr("the destination cannot be inspected"));
        if (rebasedImport.destination.fingerprint != QStringLiteral("absent"))
            return failSave(tr("prepare the imported mesh destination"), candidate,
                            tr("a file appeared at the new destination; retry Save As"));
        importDestinationOverride = &rebasedImport;
        chosenMesh->setSourcePath(candidate);
    }

    // Save As may copy the external mesh beside the new model as
    // <new stem>.<suffix>, so the two projects stop sharing one mesh file:
    // this save writes the mesh, with its unsaved edits, to the copy and
    // leaves the original file unchanged.
    if (copyExternalMesh && copyableMeshFile(chosenMesh) && pluginId.isEmpty() &&
        QFileInfo(newPath).suffix().compare(QStringLiteral("inp"), Qt::CaseInsensitive) == 0) {
        const QFileInfo source(originalMeshPath);
        const QFileInfo model(newPath);
        const QString copy = model.absoluteDir().filePath(
            model.completeBaseName() + QLatin1Char('.') +
            (source.suffix().isEmpty() ? QStringLiteral("2dm") : source.suffix()));
        const QString copyIdentity = QFileInfo(copy).canonicalFilePath();
        // Already beside the new model under that name: nothing to copy.
        if (copyIdentity != source.canonicalFilePath()) {
            for (auto *ml : meshLayers)
                if (ml != chosenMesh && !copyIdentity.isEmpty() &&
                    QFileInfo(ml->sourcePath()).canonicalFilePath() == copyIdentity)
                    return failSave(tr("copy the mesh"), copy,
                                    tr("mesh %1 already uses that file; choose another "
                                       "model name")
                                        .arg(ml->name()));
            meshCopySource = source.absoluteFilePath();
            chosenMesh->setSourcePath(copy);
        }
    }

    // Distinct writer roles must never share a destination. Compare file
    // identity as well as paths: aliases through symlinks/hard links can
    // otherwise let the model writer truncate a mesh or project sidecar.
    // Do this before synchronization too, so rejection preserves engine state.
    {
        const auto nativePath = [](const QString &path) {
#ifdef Q_OS_WIN
            return std::filesystem::path(path.toStdWString());
#else
            return std::filesystem::path(path.toUtf8().constData());
#endif
        };
        const auto sameFile = [&](const QString &a, const QString &b) {
            if (a.isEmpty() || b.isEmpty())
                return false;
            std::error_code ec;
            if (std::filesystem::equivalent(nativePath(a), nativePath(b), ec))
                return true;
            // weakly_canonical also resolves existing ancestor symlinks when
            // the final file does not exist yet. The lexical fallback covers
            // identical destinations even if the filesystem cannot resolve one.
            const auto ca = std::filesystem::weakly_canonical(nativePath(a), ec);
            if (!ec) {
                const auto cb = std::filesystem::weakly_canonical(nativePath(b), ec);
                if (!ec && ca == cb)
                    return true;
            }
            return QDir::cleanPath(QFileInfo(a).absoluteFilePath()) ==
                   QDir::cleanPath(QFileInfo(b).absoluteFilePath());
        };
        struct SaveFileRole {
            QString label;
            QString path;
        };
        QVector<SaveFileRole> outputs = {
            {tr("model output"), newPath},
            {tr("project settings output"), ProjectSerializer::sidecarPathFor(newPath)}};
        if (chosenMesh && chosenMesh->isExternalMesh() &&
            QFileInfo(newPath).suffix().compare(QStringLiteral("inp"), Qt::CaseInsensitive) == 0)
            outputs.append({tr("active mesh output"), chosenMesh->sourcePath()});
        const auto conflict = [&](const SaveFileRole &a, const SaveFileRole &b) {
            return failSave(tr("save files with conflicting paths"), newPath,
                            tr("%1 (%2) and %3 (%4) refer to the same file; "
                               "choose separate file locations")
                                .arg(a.label, a.path, b.label, b.path));
        };
        for (int i = 0; i < outputs.size(); ++i)
            for (int j = 0; j < i; ++j)
                if (sameFile(outputs[i].path, outputs[j].path))
                    return conflict(outputs[i], outputs[j]);
        const SaveFileRole sourceModel{tr("current model"), mModelLayer->modelFilePath()};
        const SaveFileRole sourceSettings{tr("current project settings"),
                                          ProjectSerializer::sidecarPathFor(sourceModel.path)};
        for (int i = 0; i < outputs.size(); ++i) {
            // A normal Save may replace its own model/settings, never the
            // other role's source. Save As must preserve those source files.
            if (i != 0 && sameFile(outputs[i].path, sourceModel.path))
                return conflict(outputs[i], sourceModel);
            if (i != 1 && sameFile(outputs[i].path, sourceSettings.path))
                return conflict(outputs[i], sourceSettings);
            // Clean layers may be different views of the selected mesh file.
            // The active layer owns that mesh write (Phase 10). Protect other
            // mesh references from model/settings writers, not from their
            // explicitly selected active view of the same resource.
            if (i >= 2)
                continue;
            for (auto *ml : meshLayers) {
                if (ml == chosenMesh || !ml->isExternalMesh())
                    continue;
                const SaveFileRole inactive{tr("inactive mesh %1").arg(ml->name()),
                                            ml->sourcePath()};
                if (sameFile(outputs[i].path, inactive.path))
                    return conflict(outputs[i], inactive);
            }
        }
        // Nor may the model replace the feature store or a file an open layer reads; a
        // GeoPackage writer writes its tables into the file it is given.
        QVector<SaveFileRole> sources;
        if (!sourceModel.path.isEmpty()) {
            const QFileInfo current(sourceModel.path);
            sources.append({tr("feature store"),
                            current.absoluteDir().filePath(current.completeBaseName() +
                                                           QStringLiteral(".features.gpkg"))});
        }
        if (canvas()) {
            for (OpenSWMMVisLayer *l : canvas()->layers()) {
                QString path;
                if (auto *series = qobject_cast<TimeSeriesLayer *>(l))
                    path = series->sourcePath();
                else if (auto *vector = qobject_cast<GISVectorLayer *>(l))
                    path = vector->filePath();
                else if (auto *raster = qobject_cast<GISRasterLayer *>(l))
                    path = raster->filePath();
                else if (auto *table = qobject_cast<TabularDataLayer *>(l))
                    path = table->sourcePath();
                else if (auto *results = qobject_cast<SWMM2DResultsLayer *>(l))
                    path = results->source() ? results->source()->sourcePath() : QString();
                if (!path.isEmpty())
                    sources.append({tr("open layer %1").arg(l->name()), path});
            }
        }
        for (const auto &source : sources)
            if (sameFile(newPath, source.path))
                return conflict(outputs[0], source);
    }

    if (chosenMesh && (chosenMesh->ownsGeneratedTopology() || chosenMesh->generatedArtifacts()) &&
        !container &&
        (!pluginId.isEmpty() ||
         QFileInfo(newPath).suffix().compare(QStringLiteral("inp"), Qt::CaseInsensitive) != 0))
        return failSave(tr("save generated mesh topology"), newPath,
                        tr("save this generated mesh as a built-in INP project first"));

    if (chosenMesh && chosenMesh->mesh().vertices.isEmpty())
        return failSave(tr("save the active mesh"), chosenMesh->sourcePath(),
                        tr("the selected mesh has no vertices"));

    if (chosenMesh &&
        chosenMesh->edgeBCs().size() != mesh::edgeSlotCount(chosenMesh->mesh().triangles.size()))
        return failSave(tr("save mesh boundary conditions"), chosenMesh->sourcePath(),
                        tr("the boundary-condition data does not match the mesh; "
                           "wait for mesh loading to finish before retrying"));

    if (chosenMesh) {
        const QString invalid =
            mesh::validateMeshSaveData(chosenMesh->mesh(), chosenMesh->edgeBCs());
        if (!invalid.isEmpty())
            return failSave(tr("validate mesh data"), chosenMesh->sourcePath(), invalid);
    }

    // Mesh edits live on the SWMM2DMeshLayer (its own MeshResult / BC SoA),
    // not in the engine that the writer below serializes. Push them into the
    // engine's in-memory 2D mesh first so vertex-Z / conveyance / BC edits are
    // saved. The engine remains the source of truth for everything the GUI
    // mesh model does not carry (coupling maps, Manning's n, units, options).
    // Inline mesh layers whose per-cell attributes could NOT reach the engine
    // (its mesh no longer matches the layer's — e.g. a mesh generated or
    // replaced this session). The engine write below would drop those edits,
    // so they are re-emitted straight into the written .inp afterwards.
    // Pushing an UNEDITED mesh is pure waste and is the single biggest cost of
    // saving a large-mesh model: the push is O(nVertices x nTriangles) inside
    // the engine (each swmm_2d_set_vertex_z rescans every triangle), which is
    // minutes at a million cells. A layer only diverges from the engine when
    // something edited it, or when it was generated/imported this session —
    // both of which leave hasUnsavedMeshEdits() true.
    QVector<SWMM2DMeshLayer *> inlineNeedsAttrPatch;
    // Counts alone do not certify that geometry reached the engine. Serialize
    // the selected inline layer on EVERY Save, including clean repeats,
    // because the engine still owns its old XY and connectivity. Only the
    // engine push retains the clean-layer fast path.
    // A container's prepared .inp carries the selected mesh inline, whatever file it came from.
    if (chosenMesh && (container || (!chosenMesh->isExternalMesh() && pluginId.isEmpty() &&
                                     QFileInfo(newPath).suffix().compare(
                                         QStringLiteral("inp"), Qt::CaseInsensitive) == 0)))
        inlineNeedsAttrPatch.append(chosenMesh);
    QVector<SWMM2DMeshLayer *> meshLayersPushed;
    int meshLayersSkipped = 0;
    if (canvas()) {
        for (SWMM2DMeshLayer *meshLayer : {chosenMesh}) {
            if (!meshLayer)
                continue;
            if (meshLayer->ownsGeneratedTopology()) {
                // Indices can refer to entirely different vertices/cells,
                // even when counts match. The layer owns full serialization
                // until the engine is reloaded, including clean repeat Saves.
                meshLayersPushed.append(meshLayer);
                continue;
            }
            // Switching to a clean layer still changes which attributes own
            // the single engine mesh. Do not skip that push on count equality.
            if (meshLayers.size() == 1 && !meshLayer->hasUnsavedMeshEdits() &&
                engineMeshMatches(mModelLayer->engine(), meshLayer->mesh())) {
                ++meshLayersSkipped;
                continue;
            }
            QStringList syncWarnings;
            bool trianglesSynced = false;
            bool writeRejected = false;
            mesh::pushMeshEditsToEngine(mModelLayer->engine(), meshLayer->mesh(),
                                        meshLayer->edgeBCs(), &syncWarnings, &trianglesSynced,
                                        &writeRejected);
            if (writeRejected)
                return failSave(tr("synchronize mesh edits"), meshLayer->sourcePath(),
                                syncWarnings.join(QLatin1String("; ")));
            for (const QString &w : syncWarnings)
                qWarning().noquote() << w;
            // Shown with the save's other warnings, not only on stderr.
            mLastSaveWarnings.append(syncWarnings);
            // GG0a — per-cell infiltration has no engine push path yet (the
            // C API binding lands in GG0f), so the engine writes the
            // [2D_INFILTRATION*] sections from whatever it parsed at open.
            // An inline mesh carrying GUI infiltration edits therefore has to
            // be re-patched even when its triangles DID reach the engine,
            // otherwise every save silently reverts them.
            const mesh::MeshResult &lm = meshLayer->mesh();
            const bool carriesInfil = !lm.infilDefaults.isEmpty() || !lm.infilOverrides.isEmpty() ||
                                      lm.infilOptions.infilStep > 0.0;
            // The patch edits .inp text; a writer plugin's file is not one.
            if ((!trianglesSynced || carriesInfil) && !meshLayer->isExternalMesh() &&
                pluginId.isEmpty() &&
                QFileInfo(newPath).suffix().compare(QStringLiteral("inp"), Qt::CaseInsensitive) ==
                    0 &&
                !inlineNeedsAttrPatch.contains(meshLayer))
                inlineNeedsAttrPatch.append(meshLayer);
            meshLayersPushed.append(meshLayer);
        }
    }
    meshSyncMs = stage.restart();

    // The layer's CRS is the one the user assigned — via the CRS picker on
    // open, the Simulation Options page, a canvas reprojection, or the .oswp.
    // Push it into the engine's [OPTIONS] CRS so the written .inp declares
    // it, whichever path set it (the reprojection path used to reach only
    // the engine's spatial frame, which the .inp writer did not read).
    // Only an authority-coded CRS is pushed: it is a single token the
    // [OPTIONS] reader round-trips verbatim, whereas re-serializing a
    // WKT-only CRS could alter the original string. A CRS the open merely
    // DEFAULTED (from [MAP] UNITS or the preferences) is never written — a
    // model that carried no CRS must stay that way; see crsAssigned().
    const SpatialReferenceSystem *srs = mModelLayer->srs();
    if (srs && mModelLayer->crsAssigned()) {
        const QString auth = srs->toAuthority();
        if (!srs->isLocal() && !auth.isEmpty() && auth != QStringLiteral("Local")) {
            char cur[512] = {};
            const bool same = swmm_get_crs(mModelLayer->engine(), cur, sizeof cur) == 0 &&
                              QString::fromUtf8(cur) == auth;
            if (!same)
                mModelLayer->setOption(QByteArrayLiteral("CRS"), auth);
        }
    }

    // Preflight the chosen external file before writing the model.
    // The engine writes inline during this Save so it
    // cannot overwrite another mesh through a stale or rebased reference.
    QString extMeshPath;
    QByteArray externalSnapshot;
    SWMM2DMeshLayer *extMeshLayer = nullptr;
    if (canvas() && pluginId.isEmpty() &&
        QFileInfo(newPath).suffix().compare(QStringLiteral("inp"), Qt::CaseInsensitive) == 0) {
        if (chosenMesh && chosenMesh->isExternalMesh()) {
            extMeshPath = chosenMesh->sourcePath();
            if (extMeshPath.isEmpty())
                return failSave(tr("read the external mesh"), extMeshPath,
                                tr("the mesh destination is empty"));
            extMeshPath = QFileInfo(extMeshPath).absoluteFilePath();
            // A Save As copy starts from the original file's content.
            const QString meshReadPath = meshCopySource.isEmpty() ? extMeshPath : meshCopySource;
            const bool newGeneratedDestination =
                chosenMesh->ownsGeneratedTopology() && !QFileInfo::exists(meshReadPath);
            if (!pendingImportedMesh && !newGeneratedDestination) {
                if (!QFileInfo(meshReadPath).isFile())
                    return failSave(tr("read the external mesh"), meshReadPath,
                                    tr("the mesh file is missing or is not a regular file"));
                QFile mf(meshReadPath);
                if (!mf.open(QIODevice::ReadOnly))
                    return failSave(tr("read the external mesh"), meshReadPath, mf.errorString());
                externalSnapshot = mf.readAll();
                ++dmReads;
                if (mf.error() != QFileDevice::NoError)
                    return failSave(tr("read the external mesh"), meshReadPath, mf.errorString());
                if (externalSnapshot.isEmpty() && !chosenMesh->ownsGeneratedTopology())
                    return failSave(tr("read the external mesh"), meshReadPath,
                                    tr("the mesh file is empty"));
                externalSnapshot = openswmmvis::roof::withoutRows(externalSnapshot);
            }
            extMeshLayer = chosenMesh;
        }
    }
    meshReadMs = stage.restart();

    QString stagedModelPath = newPath;
    QString stagedMeshPath = extMeshPath;
    const QString finalSettingsPath = ProjectSerializer::sidecarPathFor(newPath);
    QString stagedSettingsPath = finalSettingsPath;
    if (stagedSave) {
        if (chosenMesh && chosenMesh->generatedArtifacts())
            chosenMesh->generatedArtifacts()->protectInputs(saveOutputs);
        saveOutputs.protect(mModelLayer->modelFilePath(), ProjectSaveOutputs::Model);
        saveOutputs.protect(ProjectSerializer::sidecarPathFor(mModelLayer->modelFilePath()),
                            ProjectSaveOutputs::Settings);
        for (auto *ml : meshLayers) {
            if (ml->isExternalMesh())
                saveOutputs.protect(ml->sourcePath(), ProjectSaveOutputs::Mesh);
        }
        // The original of a mesh copy belongs to the old project: no output replaces it.
        saveOutputs.protect(meshCopySource, -1);
        stagedModelPath = saveOutputs.stage(newPath, ProjectSaveOutputs::Model);
        if (stagedModelPath.isEmpty())
            return failSave(tr("stage the model"), newPath, saveOutputs.error());
        if (!finalSettingsPath.isEmpty()) {
            stagedSettingsPath = saveOutputs.stage(finalSettingsPath, ProjectSaveOutputs::Settings);
            if (stagedSettingsPath.isEmpty())
                return failSave(tr("stage project settings"), finalSettingsPath,
                                saveOutputs.error());
        }
        if (!extMeshPath.isEmpty() && !pendingImportedMesh) {
            stagedMeshPath = saveOutputs.stage(extMeshPath, ProjectSaveOutputs::Mesh);
            if (stagedMeshPath.isEmpty())
                return failSave(tr("stage the external mesh"), extMeshPath, saveOutputs.error());
            QFile stagedMesh(stagedMeshPath);
            if (!stagedMesh.open(QIODevice::WriteOnly) ||
                stagedMesh.write(externalSnapshot) != externalSnapshot.size() ||
                !stagedMesh.flush())
                return failSave(tr("stage the external mesh"), extMeshPath,
                                stagedMesh.errorString());
            stagedMesh.close();
            ++dmWrites;
        }
    }
    externalSnapshot.clear();
    // Generated companion files are placed by an .inp save; a container holds the mesh.
    if (chosenMesh && chosenMesh->generatedArtifacts() && !container) {
        QString artifactError;
        if (!chosenMesh->generatedArtifacts()->prepareSave(saveOutputs, &artifactError,
                                                           importDestinationOverride))
            return failSave(tr("prepare pending mesh and terrain outputs"), newPath, artifactError);
        if (pendingImportedMesh) {
            stagedMeshPath.clear();
            for (const auto &output : saveOutputs.preparedOutputs())
                if (output.role == ProjectSaveOutputs::Mesh && output.finalPath == extMeshPath)
                    stagedMeshPath = output.stagedPath;
            if (stagedMeshPath.isEmpty())
                return failSave(tr("prepare the imported mesh"), extMeshPath,
                                tr("the import snapshot was not staged for this destination"));
            ++dmWrites;
        }
    }

    // Save As must not leave the new project writing the old project's 2D
    // results. The engine writer rebases a resolved OUTPUT_FILE so it keeps
    // naming the same physical file; when that file is the default
    // <stem>.2d.h5 beside the old model, follow the new model's name instead.
    // A name the user chose is kept, with a warning when it is now shared.
    QByteArray previousOutputFile;
    bool outputFileRenamed = false;
    const auto restoreOutputFile = qScopeGuard([&] {
        if (!saveSucceeded && outputFileRenamed && mModelLayer)
            swmm_options_set_ext(mModelLayer->engine(), "OUTPUT_FILE",
                                 previousOutputFile.constData());
    });
    const QFileInfo oldModel(mModelLayer->modelFilePath());
    const QFileInfo newModel(newPath);
    const bool modelPathChanges =
        !oldModel.filePath().isEmpty() && QDir::cleanPath(oldModel.absoluteFilePath()) !=
                                              QDir::cleanPath(newModel.absoluteFilePath());
    char outputAbsolute[4096] = {}, outputToken[4096] = {};
    if (modelPathChanges &&
        swmm_file_path_get(mModelLayer->engine(), SWMM_FILE_OUTPUT_2D, nullptr, outputAbsolute,
                           int(sizeof outputAbsolute), outputToken,
                           int(sizeof outputToken)) == SWMM_OK &&
        outputToken[0] != '\0') {
        const QString token = QString::fromUtf8(outputToken);
        const bool anchored = outputAbsolute[0] != '\0' || QFileInfo(token).isAbsolute();
        const QString current = QDir::cleanPath(
            outputAbsolute[0] != '\0' ? QString::fromUtf8(outputAbsolute)
                                      : oldModel.absoluteDir().absoluteFilePath(token));
        const QString oldDefault = QDir::cleanPath(oldModel.absoluteDir().absoluteFilePath(
            oldModel.completeBaseName() + QStringLiteral(".2d.h5")));
        if (current == oldDefault) {
            const QByteArray renamed =
                (newModel.completeBaseName() + QStringLiteral(".2d.h5")).toUtf8();
            const int renameRc =
                swmm_options_set_ext(mModelLayer->engine(), "OUTPUT_FILE", renamed.constData());
            if (renameRc != SWMM_OK)
                return failSave(tr("name the 2D results file"), newPath,
                                tr("the engine rejected %1 (code %2)")
                                    .arg(QString::fromUtf8(renamed))
                                    .arg(renameRc));
            previousOutputFile = QByteArray(outputToken);
            outputFileRenamed = true;
        } else {
            // An unresolved relative name is written as-is, so it lands in the new folder.
            const QString saved =
                anchored ? current
                         : QDir::cleanPath(newModel.absoluteDir().absoluteFilePath(token));
            // An untitled project's model is a draft file, not an original project.
            if (saved == current && !mUntitled)
                mLastSaveWarnings.append(
                    tr("The saved project writes its 2D results to the same file as the "
                       "original project (%1). Change [2D_OPTIONS] OUTPUT_FILE in Simulation "
                       "Options → 2D to keep both projects' results.")
                        .arg(QDir::toNativeSeparators(current)));
        }
    }

    QByteArray utf8 = newPath.toUtf8();
    QByteArray idUtf8 = pluginId.toUtf8();
    // The engine's warning list is cumulative, so the count taken here brackets
    // exactly what THIS write appends. The writer reports data loss through it
    // ("embedded [REACTION_*] sections are ... lost from this save", engine
    // 7d43a1ff) — before that fix the sink was never wired and the loss was
    // silent all the way to the user; reading the delta here is the GUI half.
    const int engineWarnsBefore = swmm_get_warning_count(mModelLayer->engine());
    QString registryError;
    if (!mModelLayer->flushDataObjectRegistries(&registryError))
        return failSave(tr("save model edits"), newPath, registryError);
    // Built-in INP serialization can otherwise rewrite an external mesh at
    // its OLD reference (or at an unrelated same-named Save As destination).
    // Temporarily request inline output; the GUI owns the selected external
    // file and publishes its reference below. Plugin behavior is separate.
    const bool guiOwnsMeshOutput =
        chosenMesh &&
        (container || (pluginId.isEmpty() && QFileInfo(newPath).suffix().compare(
                                                 QStringLiteral("inp"), Qt::CaseInsensitive) == 0));
    QByteArray previousMeshReference(32768, '\0');
    if (guiOwnsMeshOutput) {
        const int readRc =
            swmm_options_get_ext(mModelLayer->engine(), "MESH_FILE", previousMeshReference.data(),
                                 previousMeshReference.size());
        const int length = int(qstrlen(previousMeshReference.constData()));
        if (readRc != 0 || length == previousMeshReference.size() - 1)
            return failSave(tr("read the engine mesh reference"), newPath,
                            tr("the reference could not be read completely (code %1)").arg(readRc));
        previousMeshReference.resize(length);
        const int detachRc = swmm_options_set_ext(mModelLayer->engine(), "MESH_FILE", "");
        if (detachRc != 0)
            return failSave(tr("isolate mesh output"), newPath,
                            tr("the engine rejected inline serialization (code %1)").arg(detachRc));
    }
    // The engine enumerates every physical output, including component
    // configs and engine-owned meshes, through this synchronous mapper.
    struct MapperContext {
        ProjectSaveOutputs *outputs;
        bool container;
        QByteArray path;
    } mapper{&saveOutputs, container, {}};
    const auto mapOutput = [](void *data, const char *finalPath, int kind) -> const char * {
        auto &context = *static_cast<MapperContext *>(data);
        // Kind 3 is a copy of an input file a container restored, written beside the .inp so the
        // .inp does not depend on the container. A container save refuses it: the container it
        // writes embeds the restored copy under its own name.
        const bool inputCopy = kind == 3;
        if (inputCopy && context.container)
            return nullptr;
        if (!inputCopy &&
            (kind < ProjectSaveOutputs::Model || kind > ProjectSaveOutputs::Component))
            return nullptr;
        const auto role =
            inputCopy ? ProjectSaveOutputs::Auxiliary : static_cast<ProjectSaveOutputs::Role>(kind);
        context.path =
            context.outputs
                ->stage(QString::fromUtf8(finalPath), role, kind == ProjectSaveOutputs::Model)
                .toUtf8();
        return context.path.isEmpty() ? nullptr : context.path.constData();
    };
    modelWriteStarted = !stagedSave;
    const int rc = stagedSave ? swmm_model_write_staged(mModelLayer->engine(), utf8.constData(),
                                                        mapOutput, &mapper)
                              : swmm_model_write_with_plugin(mModelLayer->engine(),
                                                             utf8.constData(), idUtf8.constData());
    if (guiOwnsMeshOutput) {
        const int restoreRc = swmm_options_set_ext(mModelLayer->engine(), "MESH_FILE",
                                                   previousMeshReference.constData());
        if (restoreRc != 0)
            return failSave(tr("restore the engine mesh reference"), newPath,
                            tr("the engine rejected the reference (code %1)").arg(restoreRc));
    }
    engineWriteMs = stage.restart();
    if (rc == 0) {
        const int engineWarnsAfter = swmm_get_warning_count(mModelLayer->engine());
        for (int i = engineWarnsBefore; i < engineWarnsAfter; ++i)
            mLastSaveWarnings.append(
                QString::fromUtf8(swmm_get_warning_at(mModelLayer->engine(), i)).trimmed());
        // Neither file format can hold a series without rows, so the name
        // is not written. Say so instead of dropping it silently.
        const int tableCount = swmm_table_count(mModelLayer->engine());
        for (int i = 0; i < tableCount; ++i) {
            int type = -1, points = -1;
            char resolved[1024] = {}, authored[1024] = {};
            const char *id = swmm_table_id(mModelLayer->engine(), i);
            if (!id || swmm_table_get_type(mModelLayer->engine(), i, &type) != SWMM_OK ||
                type != 0 /* TIMESERIES */ ||
                swmm_table_get_point_count(mModelLayer->engine(), i, &points) != SWMM_OK ||
                points != 0)
                continue;
            swmm_file_path_get(mModelLayer->engine(), SWMM_FILE_TIMESERIES_DATA, id, resolved,
                               int(sizeof(resolved)), authored, int(sizeof(authored)));
            if (authored[0] == '\0' && resolved[0] == '\0')
                mLastSaveWarnings.append(
                    tr("Time series '%1' has no rows and was not saved.").arg(QString::fromUtf8(id)));
        }
    }
    if (rc != 0) {
        // The engine forwards its writer diagnostics (the failing file and
        // OS reason) to the warning list on failure too; surface them.
        QStringList engineReasons;
        const int engineWarnsAfter = swmm_get_warning_count(mModelLayer->engine());
        for (int i = engineWarnsBefore; i < engineWarnsAfter; ++i)
            engineReasons.append(
                QString::fromUtf8(swmm_get_warning_at(mModelLayer->engine(), i)).trimmed());
        QString reason = stagedSave ? tr("the built-in writer failed (code %1)").arg(rc)
                                    : tr("writer %1 failed (code %2)").arg(pluginId).arg(rc);
        if (!saveOutputs.error().isEmpty())
            engineReasons.append(saveOutputs.error());
        if (!engineReasons.isEmpty())
            reason += QStringLiteral(": ") + engineReasons.join(QStringLiteral("; "));
        return failSave(tr("write the model"), newPath, reason);
    }
    // Outputs the model names itself ([FILES] SAVE, [RESTART] RECORD_FILE)
    // keep naming the same files after Save As. Warn for each one the
    // original project, as saved on disk, also writes.
    if (stagedSave && modelPathChanges && !mUntitled) {
        const QStringList original =
            SimulationRunner::namedOutputPaths(oldModel.absoluteFilePath());
        for (const QString &path : SimulationRunner::namedOutputPaths(stagedModelPath)) {
            for (const QString &theirs : original) {
                if (!SimulationRunner::sameFilePath(path, theirs))
                    continue;
                mLastSaveWarnings.append(
                    tr("The saved project writes %1, which the original project also writes. "
                       "Rename that file in the saved project to keep both projects' outputs.")
                        .arg(QDir::toNativeSeparators(path)));
                break;
            }
        }
    }
    // Prepare GUI-owned attributes and boundaries on the staged mesh. The
    // engine's inline output may contain stale topology and is not its source.
    if (!extMeshPath.isEmpty()) {
        QString patchErr;
        mesh::InpMeshWriter::UnitInfo units;
        units.linearUnitName = extMeshLayer->meshUnitsSI() ? QStringLiteral("SI (m)")
                                                           : QStringLiteral("project units");
        const bool replacement = extMeshLayer->ownsGeneratedTopology();
        if (replacement &&
            !mesh::InpMeshWriter::validateTopologyReplacement(stagedModelPath, &patchErr))
            return failSave(tr("replace mesh topology"), newPath, patchErr);
        const bool meshWritten =
            replacement && !extMeshLayer->preservesImportedSections()
                ? mesh::InpMeshWriter::replaceMeshSections(stagedMeshPath, extMeshLayer->mesh(),
                                                           extMeshLayer->edgeBCs(), &patchErr,
                                                           0.035, &units)
                : mesh::InpMeshWriter::patchMeshSections(stagedMeshPath, extMeshLayer->mesh(),
                                                         extMeshLayer->edgeBCs(), &patchErr);
        if (!meshWritten)
            return failSave(tr("save the external mesh"), extMeshPath, patchErr);
        ++dmReads;
        ++dmWrites;
        meshPatchMs = stage.restart();
        QString meshErr;
        if (!mesh::InpMeshWriter::writePreparedMeshFileRef(stagedModelPath, extMeshPath,
                                                           stagedMeshPath, &meshErr))
            return failSave(tr("save the mesh reference"), newPath, meshErr);
        meshRefMs = stage.restart();
    }

    // Write the inline layer's complete GUI-owned payload, even when the
    // engine accepted its indexed attributes. Geometry has no corresponding
    // synchronization setters. Counts must still match:
    // replacement/remapping of other mesh-indexed model data is separate work.
    for (SWMM2DMeshLayer *ml : inlineNeedsAttrPatch) {
        mesh::InpMeshWriter::UnitInfo units;
        units.linearUnitName =
            ml->meshUnitsSI() ? QStringLiteral("SI (m)") : QStringLiteral("project units");
        QString patchErr;
        const bool meshWritten =
            ml->ownsGeneratedTopology()
                ? mesh::InpMeshWriter::replaceMeshSections(stagedModelPath, ml->mesh(),
                                                           ml->edgeBCs(), &patchErr, 0.035, &units)
                : mesh::InpMeshWriter::patchMeshSections(stagedModelPath, ml->mesh(), ml->edgeBCs(),
                                                         &patchErr, 0.035, &units);
        if (!meshWritten)
            return failSave(tr("save the inline mesh"), newPath, patchErr);
    }
    inlinePatchMs = stage.restart();

    // Slice RB.1+2 — sidecar auto-create. Every successful built-in .inp
    // or container write also produces a project settings file
    // (sidecarPathFor). Other plugin-driven writes are deliberately
    // skipped — those are standalone exports per Slice AA-3.5 contract.
    // RB.2: log a one-line "Creating sibling project file:" sentinel the
    // first time the sidecar appears on disk so the user sees the
    // auto-create. Subsequent saves of an existing .oswp are silent.
    if (stagedSave) {
        const QString oswpPath = finalSettingsPath;
        if (!oswpPath.isEmpty()) {
            QString sidecarErr;
            bool sidecarSaved = false;
            {
                // Serialize paths relative to the proposed Save As location,
                // but publish the new identity only after the sidecar commits.
                const QPointer<SWMMModelLayer> savingModel(mModelLayer);
                const QPointer<SWMM2DMeshLayer> savingMesh(chosenMesh);
                const bool signalsWereBlocked = savingModel->blockSignals(true);
                const QString originalPath = savingModel->modelFilePath();
                setProperty("ioSaveSourcePath", originalPath);
                const QString originalMeshPath = savingMesh ? savingMesh->sourcePath() : QString();
                const auto restorePath = qScopeGuard([owner, savingModel, savingMesh, originalPath,
                                                      originalMeshPath, signalsWereBlocked] {
                    if (savingModel)
                        savingModel->setModelFilePath(originalPath);
                    if (owner)
                        owner->setProperty("ioSaveSourcePath", QVariant());
                    if (savingMesh)
                        savingMesh->setSourcePath(originalMeshPath);
                    if (savingModel)
                        savingModel->blockSignals(signalsWereBlocked);
                });
                savingModel->setModelFilePath(newPath);
                // Reopened, a container's mesh comes from the container itself.
                if (savingMesh && (container || !savingMesh->isExternalMesh()))
                    savingMesh->setSourcePath(newPath);
                sidecarSaved = ProjectSerializer::saveToFile(stagedSettingsPath, this, &sidecarErr);
            }
            if (!owner || owner->isClosing() || !stateRegistry ||
                !stateRegistry->isCurrent(sessionId, owner.data())) {
                *errorOut = tr("The project changed or closed while collecting project settings.");
                return false;
            }
            if (!sidecarSaved) {
                return failSave(tr("stage project settings"), oswpPath, sidecarErr);
            }
        }
    }
    oswpMs = stage.restart();

    if (stagedSave) {
        QString validationError;
        QStringList validationWarnings;
        const auto *expectedMesh = chosenMesh ? &chosenMesh->mesh() : nullptr;
        // A container is written from the engine that validated the prepared .inp, so a model
        // that fails validation never reaches it.
        ProjectSaveValidation::PreparedModelWriter writeContainer;
        if (container)
            writeContainer = [&](SWMM_Engine prepared, QString *error, QStringList *warnings) {
                // Validation leaves [PLUGINS] out of the model it opens; the container keeps them.
                SWMM_Engine live = mModelLayer->engine();
                int plugins = 0;
                swmm_plugins_count(live, &plugins);
                for (int i = 0; i < plugins; ++i) {
                    char plugin[4096] = {}, args[4096] = {};
                    if (swmm_plugin_get(live, i, plugin, int(sizeof plugin), args,
                                        int(sizeof args)) != SWMM_OK ||
                        swmm_plugin_set(prepared, plugin, args) != SWMM_OK) {
                        *error = tr("plugin %1 could not be kept").arg(QString::fromUtf8(plugin));
                        return false;
                    }
                }
                const int before = swmm_get_warning_count(prepared);
                const int written =
                    swmm_model_write_with_plugin(prepared, utf8.constData(), idUtf8.constData());
                for (int i = before; i < swmm_get_warning_count(prepared); ++i)
                    warnings->append(QString::fromUtf8(swmm_get_warning_at(prepared, i)).trimmed());
                if (written != 0) {
                    *error = tr("writer %1 failed (code %2): %3")
                                 .arg(pluginId)
                                 .arg(written)
                                 .arg(QString::fromUtf8(swmm_get_last_error_msg(prepared)));
                    return false;
                }
                modelWriteStarted = true;
                return true;
            };
        if (!ProjectSaveValidation::validate(
                saveOutputs, mModelLayer->engine(), &validationError, &validationWarnings,
                expectedMesh ? expectedMesh->vertices.size() : -1,
                expectedMesh ? expectedMesh->triangles.size() : -1,
                expectedMesh ? expectedMesh->quadCount() : -1, writeContainer))
            return failSave(container ? tr("validate and write the model")
                                      : tr("validate the prepared project"),
                            newPath, validationError);
        mLastSaveWarnings.append(validationWarnings);
        validationMs = stage.restart();
        const bool settingsExisted = QFile::exists(finalSettingsPath);
        if (container) {
            // The container is written. Place the settings; the prepared .inp and its
            // companions are discarded with the transaction.
            if (!finalSettingsPath.isEmpty()) {
                QFile prepared(stagedSettingsPath);
                QSaveFile settings(finalSettingsPath);
                if (!prepared.open(QIODevice::ReadOnly) || !settings.open(QIODevice::WriteOnly) ||
                    settings.write(prepared.readAll()) < 0 || !settings.commit())
                    return failSave(tr("write project settings"), finalSettingsPath,
                                    prepared.error() != QFileDevice::NoError
                                        ? prepared.errorString()
                                        : settings.errorString());
            }
        } else if (!saveOutputs.publish()) {
            return failSave(tr("publish the prepared project"), newPath, saveOutputs.error());
        }
        if (chosenMesh && chosenMesh->generatedArtifacts() && !container)
            chosenMesh->generatedArtifacts()->markPublished(extMeshPath);
        if (!extMeshPath.isEmpty()) {
            ++dmReads;
            ++dmWrites;
        }
        if (!finalSettingsPath.isEmpty() && !settingsExisted)
            qInfo().noquote()
                << QStringLiteral("Creating sibling project file: %1").arg(finalSettingsPath);
    }

    // A container leaves the session's mesh file and reference as they were.
    if (guiOwnsMeshOutput && !container) {
        const QByteArray finalReference =
            chosenMesh->isExternalMesh()
                ? QFileInfo(chosenMesh->sourcePath()).absoluteFilePath().toUtf8()
                : QByteArray();
        const int refRc =
            swmm_options_set_ext(mModelLayer->engine(), "MESH_FILE", finalReference.constData());
        if (refRc != 0)
            return failSave(tr("adopt the saved mesh reference"), newPath,
                            tr("the engine rejected the reference (code %1)").arg(refRc));
    }

    if (chosenMesh && !chosenMesh->isExternalMesh())
        chosenMesh->setSourcePath(newPath);

    // If saved to a new path, point the layer at it so subsequent Save targets the new file.
    if (newPath != mModelLayer->modelFilePath()) {
        // Per-project settings are keyed by path: drop whatever an older
        // project at newPath left there and carry this project's across.
        openswmmvis::moveProjectSettings(mUntitled ? QString() : mModelLayer->modelFilePath(),
                                         newPath);
        mModelLayer->setModelFilePath(newPath);
    }
    // First successful Save As of an untitled project — promote it. The
    // model lived only in memory until now, so there is nothing on disk to
    // clean up; adopt the file's base name so the Layers panel drops
    // "Untitled" too.
    if (mUntitled) {
        mUntitled = false;
        mModelLayer->setName(QFileInfo(newPath).baseName());
        updateWindowTitle();
    }
    saveSucceeded = true;
    if (chosenMesh)
        chosenMesh->setImportNeedsSaveAsRebase(false);
    setHasChanges(false);
    // Only now that the write is known to have succeeded: a failed save must
    // leave the layers dirty so the next attempt re-pushes them.
    for (SWMM2DMeshLayer *ml : meshLayersPushed) {
        ml->setMeshEditsSaved();
        // A later .inp save still places a generated mesh's companion files.
        if (!container)
            ml->setGeneratedArtifacts({});
    }
    if (stagedSave)
        setExtensionProjectIdentity({}, finalSettingsPath);

    qCInfo(lcSavePerf).nospace() << "[save][stages] meshPushed=" << meshLayersPushed.size()
                                 << " meshSkipped=" << meshLayersSkipped
                                 << " meshSync=" << meshSyncMs << " meshRead=" << meshReadMs
                                 << " engineWrite=" << engineWriteMs << " meshPatch=" << meshPatchMs
                                 << " meshRef=" << meshRefMs << " inlinePatch=" << inlinePatchMs
                                 << " oswp=" << oswpMs << " validation=" << validationMs
                                 << " dmReads=" << dmReads << " dmWrites=" << dmWrites
                                 << " total=" << total.elapsed() << " ms";

    // The saved file is the working copy the history compares: re-read it.
    mScenarioService->setProjectPath(modelFilePath());
    mScenarioService->refreshAfterSave();
    // Emitted last so subscribers see the save fully settled (sidecars
    // written, mesh references patched). Every save path funnels through
    // here — Save, Save As, auto-save-before-run, the 2D OUTPUT_FILE
    // default — so one connection in SWMMVis covers them all.
    operation.succeed();
    const auto saveWarnings = mLastSaveWarnings;
    if (!saveWarnings.isEmpty())
        emit saveCompletedWithEngineWarnings(saveWarnings);
    return true;
}

// ---------------------------------------------------------------------------
// Close event — prompt if unsaved changes
// ---------------------------------------------------------------------------
// Measure panel helpers
// ---------------------------------------------------------------------------

bool SWMMVisProjectWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == mCanvas && event->type() == QEvent::Resize && mMeasurePanel &&
        mMeasurePanel->isVisible()) {
        repositionMeasurePanel();
    }
    if (watched == mCanvas && event->type() == QEvent::Resize && mCompareBar &&
        mCompareBar->isVisible())
        repositionCompareBar();
    if (watched == mCanvas && event->type() == QEvent::Resize && mDeltasBar &&
        mDeltasBar->isVisible())
        repositionDeltasBar();
    if (mFollowNotice && mFollowNotice->isVisible() &&
        (event->type() == QEvent::Resize || event->type() == QEvent::Show ||
         event->type() == QEvent::Hide) &&
        (watched == mCanvas || watched == mCompareBar || watched == mDeltasBar))
        repositionFollowNotice();
    return QMdiSubWindow::eventFilter(watched, event);
}

// ---------------------------------------------------------------------------
// Scenario compare (HydroCouple/openswmm.gui#20, design screen 01)
// ---------------------------------------------------------------------------

namespace
{

/// A map overlay's legend as a card over @p canvas that the user can drag (issue #26). Where it
/// is dropped is kept in the settings under @p name, so it outlives the window, which a scenario
/// switch opens again.
openswmmvis::ui::MapLegendCard *addLegendCard(MapCanvas *canvas, const QString &name,
                                              openswmmvis::ui::MapLegendCard::Measure measure,
                                              openswmmvis::ui::MapLegendCard::Paint paint)
{
    using openswmmvis::ui::MapLegendCard;
    auto *card = new MapLegendCard(std::move(measure), std::move(paint), canvas);
    card->setObjectName(name);
    const QPointer<MapCanvas> map(canvas);
    card->setScaleBarAtLeft([map] {
        const ScaleBarSettings *bar = map ? map->scaleBarSettings() : nullptr;
        return bar && map->showScaleBar() && bar->position() == ScaleBarSettings::BottomLeft;
    });
    // It keeps to the map's part for decorations, and its corner follows the scale bar.
    card->setArea([map] { return map ? map->decorationRect() : QRect(); });
    QObject::connect(canvas, &MapCanvas::decorationMarginsChanged, card, &MapLegendCard::refresh);
    QObject::connect(canvas, &MapCanvas::showScaleBarChanged, card, &MapLegendCard::refresh);
    if (ScaleBarSettings *bar = canvas->scaleBarSettings())
        QObject::connect(bar, &ScaleBarSettings::changed, card, &MapLegendCard::refresh);

    const QString key = QStringLiteral("SWMMVis/MapLegends/") + name;
    if (const QVariant saved = QSettings().value(key); saved.isValid())
        card->setPlacement(saved.toPointF());
    QObject::connect(card, &MapLegendCard::placementChanged, card, [card, key] {
        QSettings settings;
        if (const std::optional<QPointF> placement = card->placement())
            settings.setValue(key, *placement);
        else
            settings.remove(key);
    });
    return card;
}

} // namespace

void SWMMVisProjectWindow::setupScenarioCompare()
{
    using openswmmvis::history::ChangeSetModel;
    // The changes' views describe objects from the model open in this window.
    ChangeSetModel *changes = mScenarioService->changes();
    const QPointer<SWMMVisProjectWindow> self(this);
    changes->setDescriber(openswmmvis::history::engineObjectDescriber([self]() -> SWMM_Engine {
        SWMMModelLayer *layer = self ? self->modelLayer() : nullptr;
        return layer ? layer->engine() : nullptr;
    }));

    // The bar floats over the top of the map, as the Measure panel floats at its bottom: the
    // canvas stays this window's widget, which tools and layers rely on (canvas->parent()).
    mCompareBar = new openswmmvis::ui::ScenarioCompareBar(mCanvas);
    mCompareBar->hide();
    mCompareBar->setService(mScenarioService);
    ScenarioChangesOverlay *overlay = mCompareBar->overlay();
    // Never removed: the bar, a child of the canvas, dies while the canvas is being destroyed.
    mCanvas->addOverlay(overlay);
    const QPointer<openswmmvis::ui::ScenarioCompareBar> bar(mCompareBar);
    const QPointer<openswmmvis::ui::MapLegendCard> legend = addLegendCard(
        mCanvas, QStringLiteral("scenarioChangesLegend"),
        [bar](const QFont &base) { return bar ? bar->overlay()->legendSize(base) : QSizeF(); },
        [bar](QPainter &p, const QPointF &at) {
            if (bar)
                bar->overlay()->paintLegend(p, at);
        });

    // Through the 3D view when the project has one: it repaints its overlay widget and the canvas.
    const auto repaint = [this, legend] {
        IMapSurface *surface = mGlobe ? static_cast<IMapSurface *>(mGlobe) : mCanvas;
        surface->invalidate(IMapSurface::Overlay, QStringLiteral("scenario-changes"));
        if (legend)
            legend->refresh();
    };
    connect(mCompareBar, &openswmmvis::ui::ScenarioCompareBar::overlayChanged, this, repaint);
    connect(mCompareBar, &openswmmvis::ui::ScenarioCompareBar::closeRequested, mCompareBar,
            &QWidget::hide);
    // Side by side and Swipe (G15): the compared revision on a second map, kept in step with the
    // compare.
    connect(mCompareBar, &openswmmvis::ui::ScenarioCompareBar::viewChanged, this,
            [this] { setSideBySide(mCompareBar->isTwoMaps()); });
    connect(mCompareBar->linkCheck(), &QCheckBox::toggled, this, [this](bool linked) {
        if (mSideBySide)
            mSideBySide->setLinked(linked);
    });
    connect(mScenarioService, &openswmmvis::history::ScenarioService::compareChanged, this, [this] {
        if (mSideBySide && mScenarioService->compareFromRevision() != mSideBySide->revisionId())
            showSideBySideRevision();
    });
    // Model coordinates to the scene: the canvas CRS, then y flipped.
    const auto bindTransform = [this, overlay, repaint] {
        const auto toCanvas = modelToCanvas();
        overlay->setModelToScene([toCanvas](const QPointF &p) {
            const QPointF c = toCanvas(p);
            return QPointF(c.x(), -c.y());
        });
        overlay->rebuild();
        repaint();
    };
    bindTransform();
    connect(mCanvas, &MapCanvas::canvasSRSChanged, this, bindTransform);
    connect(mScenarioService, &openswmmvis::history::ScenarioService::stateChanged, this,
            [this, changes, bindTransform] {
                // The units and the model's CRS follow the file the service just read.
                SWMMModelLayer *layer = modelLayer();
                const SWMM_Engine engine = layer ? layer->engine() : nullptr;
                changes->setFlowUnits(openswmmvis::history::engineFlowUnits(engine));
                changes->setMapUnits(openswmmvis::history::engineMapUnits(engine));
                bindTransform();
            });

    // One selection: an object picked on the map selects its change, and a change picked in the
    // table or the details selects its object on the map when the working copy holds it.
    const auto refKind = [](const SWMMObjectRef &ref) -> QString {
        switch (ref.objectType) {
        case SWMMObjectRef::Node:
            return QStringLiteral("node");
        case SWMMObjectRef::Link:
            return QStringLiteral("link");
        case SWMMObjectRef::Subcatchment:
            return QStringLiteral("subcatchment");
        default:
            return {};
        }
    };
    connect(mSelectionManager, &SelectionManager::selectionChanged, this,
            [this, changes, refKind](const QSet<SWMMObjectRef> &current) {
                if (mSyncingChangeSelection)
                    return;
                QString kind, id;
                if (current.size() == 1) {
                    kind = refKind(*current.begin());
                    id = current.begin()->name;
                }
                const QScopedValueRollback<bool> guard(mSyncingChangeSelection, true);
                if (!kind.isEmpty() && !changes->changesOf(kind, id).isEmpty())
                    changes->setSelectedObject(kind, id);
                else if (!changes->selectedId().isEmpty())
                    changes->setSelectedObject({}, {});
            });
    connect(changes, &ChangeSetModel::selectedObjectChanged, this,
            [this, changes](const QString &kind, const QString &id) {
                if (mSyncingChangeSelection || id.isEmpty())
                    return;
                const auto &geometry = changes->describer().geometry;
                if (!geometry || geometry(kind, id).isEmpty())
                    return; // not in the working copy: a removed object
                const SWMMObjectRef::ObjectType type =
                    kind == QLatin1String("node")   ? SWMMObjectRef::Node
                    : kind == QLatin1String("link") ? SWMMObjectRef::Link
                                                    : SWMMObjectRef::Subcatchment;
                const QScopedValueRollback<bool> guard(mSyncingChangeSelection, true);
                mSelectionManager->select(SWMMObjectRef(type, id));
            });
}

openswmmvis::ui::SideBySideView *SWMMVisProjectWindow::sideBySideView() const
{
    return mSideBySide.data();
}

void SWMMVisProjectWindow::setSideBySide(bool on)
{
    using openswmmvis::ui::SideBySideView;
    if (!mCompareBar)
        return;
    ScenarioChangesOverlay *overlay = mCompareBar->overlay();
    if (!on) {
        ++mSideBySideLoad;
        delete mSideBySide.data();
        if (!mSideBySideFolder.isEmpty())
            QDir(mSideBySideFolder).removeRecursively();
        mSideBySideFolder.clear();
        overlay->setSide(ScenarioChangesOverlay::Side::Both);
        emit mCompareBar->overlayChanged();
        if (mSideBySideFrom3D) {
            mSideBySideFrom3D = false;
            setMapRenderer(MapRenderer::Scene3D);
        }
        return;
    }
    if (mSideBySide) {
        // Side by side and Swipe share the maps and the revision (C4-10).
        mSideBySide->setSwipe(mCompareBar->isSwipe());
        repositionCompareBar();
        return;
    }
    // Two maps in 2D: the 3D view steps aside while they are shown, and comes back after.
    if (mMapRenderer == MapRenderer::Scene3D) {
        mSideBySideFrom3D = true;
        setMapRenderer(MapRenderer::Canvas2D);
    }
    overlay->setSide(ScenarioChangesOverlay::Side::Target);
    emit mCompareBar->overlayChanged();
    mSideBySide = new SideBySideView(mCanvas, mSelectionManager, mScenarioService, this);
    mSideBySide->setLinked(mCompareBar->linkCheck()->isChecked());
    mSideBySide->setSwipe(mCompareBar->isSwipe());
    repositionCompareBar();
    showSideBySideRevision();
}

void SWMMVisProjectWindow::showSideBySideRevision()
{
    const QString revision = mScenarioService->compareFromRevision();
    const QString model = mModelLayer ? mModelLayer->modelFilePath() : QString();
    if (!mSideBySide || revision.isEmpty() || model.isEmpty())
        return;
    // Beside the model, as its snapshots are (.swmmvis/<purpose>/), and removed after.
    if (!mSideBySideFolder.isEmpty())
        QDir(mSideBySideFolder).removeRecursively();
    mSideBySideFolder =
        QFileInfo(model).absolutePath() + QStringLiteral("/.swmmvis/compare/") + revision.left(12);
    QDir().mkpath(mSideBySideFolder);
    const QString inp = mSideBySideFolder + QStringLiteral("/model.inp");
    const quint64 load = ++mSideBySideLoad;
    const QPointer<SWMMVisProjectWindow> self(this);
    mScenarioService->exportModel(
        revision, inp, [self, load, revision, inp](const openswmmvis::history::Result &r) {
            if (!self || load != self->mSideBySideLoad || !self->mSideBySide)
                return;
            QString error = r.error;
            if (r.ok()) {
                const auto toCanvas = self->modelToCanvas();
                const auto toScene = [toCanvas](const QPointF &p) {
                    const QPointF c = toCanvas(p);
                    return QPointF(c.x(), -c.y());
                };
                if (self->mSideBySide->showRevision(
                        revision, inp, self->mModelLayer ? self->mModelLayer->srs() : nullptr,
                        toScene, &error))
                    return;
            }
            emit self->mScenarioService->operationFailed(tr("Side by side"), error);
        });
}

void SWMMVisProjectWindow::showCompareBar()
{
    if (!mCompareBar)
        return;
    // One bar over the map at a time.
    if (mDeltasBar)
        mDeltasBar->hide();
    mCompareBar->show();
    repositionCompareBar();
}

void SWMMVisProjectWindow::showResultDeltas()
{
    if (!mDeltasBar)
        return;
    if (mCompareBar)
        mCompareBar->hide();
    mDeltasBar->show();
    mDeltasBar->showLatest();
    repositionDeltasBar();
}

QString SWMMVisProjectWindow::toolScenarioRefusal() const
{
    if (!mScenarioService || !mScenarioService->isAvailable())
        return mScenarioService ? mScenarioService->unavailableReason()
                                : tr("This model has no history.");
    const openswmmvis::history::State &state = mScenarioService->state();
    if (!state.ok())
        return state.error;
    if (state.status.baseRevisionId.isEmpty())
        return tr("The project has no revision yet: commit it first.");
    return {};
}

bool SWMMVisProjectWindow::startToolScenario(
    const QString &name, const QString &description,
    std::function<void(const openswmmvis::history::Result &)> done, QString *error)
{
    using openswmmvis::history::Result;
    using openswmmvis::history::ScenarioService;
    const auto refuse = [error](const QString &text) {
        if (error)
            *error = text;
        return false;
    };
    if (const QString refusal = toolScenarioRefusal(); !refusal.isEmpty())
        return refuse(refusal);
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return refuse(tr("Name the scenario."));
    for (const auto &ref : mScenarioService->state().refs)
        if (ref.name == trimmed)
            return refuse(tr("%1 exists: choose another name.").arg(trimmed));
    // Unsaved changes are saved first, as Switch does: they may be no change at all once saved.
    if (hasChanges()) {
        QString saveError;
        if (!save(&saveError))
            return refuse(saveError.isEmpty() ? tr("The model could not be saved.") : saveError);
    }
    const auto fail = [done](const QString &text) {
        Result r;
        r.code = -1;
        r.error = text;
        if (done)
            done(r);
    };
    // The draft is read after the refresh the save queued, so the state is the saved one there.
    const QPointer<ScenarioService> service(mScenarioService);
    service->journalDraft([service, trimmed, description, done, fail](const Result &) {
        if (!service)
            return;
        const openswmmvis::history::State &state = service->state();
        if (state.status.dirty) {
            fail(tr("The model has uncommitted changes: commit or park them first."));
            return;
        }
        service->createScenario(trimmed, state.status.baseRevisionId, description.trimmed(),
                                [service, trimmed, done](const Result &r) {
                                    if (!r.ok() || !service) {
                                        if (done)
                                            done(r);
                                        return;
                                    }
                                    service->switchTo(trimmed, SWMM_SCN_REFUSE, done);
                                });
    });
    return true;
}

bool SWMMVisProjectWindow::commitToolEdit(
    const QString &message, std::function<void(const openswmmvis::history::Result &)> done,
    QString *error)
{
    using openswmmvis::history::Result;
    const auto refuse = [error](const QString &text) {
        if (error)
            *error = text;
        return false;
    };
    if (!mScenarioService || !mScenarioService->isAvailable())
        return refuse(mScenarioService ? mScenarioService->unavailableReason()
                                       : tr("This model has no history."));
    if (isClosing())
        return refuse(tr("The model is closing."));
    if (hasChanges()) {
        QString saveError;
        if (!save(&saveError))
            return refuse(saveError.isEmpty() ? tr("The model could not be saved.") : saveError);
    }
    mScenarioService->commit(message, [done](const Result &r) {
        if (!done)
            return;
        if (r.code == SWMM_SCN_NOTHING_TO_COMMIT) {
            Result none;
            none.code = -1;
            none.error = tr("The model has no changes to commit.");
            done(none);
            return;
        }
        done(r);
    });
    return true;
}

void SWMMVisProjectWindow::repositionDeltasBar()
{
    if (!mDeltasBar || !mCanvas)
        return;
    mDeltasBar->setGeometry(0, 0, mCanvas->width(), mDeltasBar->sizeHint().height());
    mDeltasBar->raise();
}

openswmmvis::ui::FollowNotice *SWMMVisProjectWindow::followNotice()
{
    if (!mFollowNotice) {
        mFollowNotice = new openswmmvis::ui::FollowNotice(mCanvas);
        mFollowNotice->hide();
        // It sits under the bars: it follows their size and whether they are shown.
        for (QWidget *bar :
             {static_cast<QWidget *>(mCompareBar), static_cast<QWidget *>(mDeltasBar)})
            if (bar)
                bar->installEventFilter(this);
    }
    return mFollowNotice;
}

void SWMMVisProjectWindow::repositionFollowNotice()
{
    if (!mFollowNotice || !mCanvas || !mFollowNotice->isVisible())
        return;
    // Under the bar over the map, if one is shown.
    int top = 14;
    for (const QWidget *bar :
         {static_cast<const QWidget *>(mCompareBar), static_cast<const QWidget *>(mDeltasBar)})
        if (bar && bar->isVisible())
            top += bar->height();
    const int width = qMax(200, mCanvas->width() - 32);
    mFollowNotice->setGeometry(16, top, width, mFollowNotice->heightForWidth(width));
    mFollowNotice->raise();
}

void SWMMVisProjectWindow::showFollowNotice()
{
    followNotice()->show();
    repositionFollowNotice();
}

void SWMMVisProjectWindow::setupResultDeltas()
{
    // Like the compare bar: it floats over the top of the map, and its overlay draws the
    // working copy's objects colored by how a result changed between two runs.
    const QPointer<SWMMVisProjectWindow> self(this);
    const auto engine = [self]() -> SWMM_Engine {
        SWMMModelLayer *layer = self ? self->modelLayer() : nullptr;
        return layer ? layer->engine() : nullptr;
    };
    mDeltasBar = new openswmmvis::ui::ResultDeltasBar(mCanvas);
    mDeltasBar->hide();
    mDeltasBar->setObjectIds([engine](const QString &kind) {
        return openswmmvis::history::engineObjectIds(engine(), kind);
    });
    mDeltasBar->setFlowUnits([engine] { return openswmmvis::history::engineFlowUnits(engine()); });
    mDeltasBar->setService(mScenarioService);
    ResultDeltasOverlay *overlay = mDeltasBar->overlay();
    overlay->setGeometry(openswmmvis::history::engineObjectDescriber(engine).geometry);
    // Never removed: the bar, a child of the canvas, dies while the canvas is being destroyed.
    mCanvas->addOverlay(overlay);
    const QPointer<openswmmvis::ui::ResultDeltasBar> bar(mDeltasBar);
    const QPointer<openswmmvis::ui::MapLegendCard> legend = addLegendCard(
        mCanvas, QStringLiteral("resultDeltasLegend"),
        [bar](const QFont &base) { return bar ? bar->overlay()->legendSize(base) : QSizeF(); },
        [bar](QPainter &p, const QPointF &at) {
            if (bar)
                bar->overlay()->paintLegend(p, at);
        });

    const auto repaint = [this, legend] {
        IMapSurface *surface = mGlobe ? static_cast<IMapSurface *>(mGlobe) : mCanvas;
        surface->invalidate(IMapSurface::Overlay, QStringLiteral("result-deltas"));
        if (legend)
            legend->refresh();
    };
    connect(mDeltasBar, &openswmmvis::ui::ResultDeltasBar::overlayChanged, this, repaint);
    connect(mDeltasBar, &openswmmvis::ui::ResultDeltasBar::closeRequested, mDeltasBar,
            &QWidget::hide);
    const auto bindTransform = [this, overlay, repaint] {
        const auto toCanvas = modelToCanvas();
        overlay->setModelToScene([toCanvas](const QPointF &p) {
            const QPointF c = toCanvas(p);
            return QPointF(c.x(), -c.y());
        });
        overlay->rebuild();
        repaint();
    };
    bindTransform();
    connect(mCanvas, &MapCanvas::canvasSRSChanged, this, bindTransform);
    connect(mScenarioService, &openswmmvis::history::ScenarioService::stateChanged, this,
            bindTransform);
}

bool SWMMVisProjectWindow::showControlAction(const QString &link, const QString &change)
{
    SWMM_Engine engine = mModelLayer ? mModelLayer->engine() : nullptr;
    if (!engine || link.isEmpty() || swmm_link_index(engine, link.toUtf8().constData()) < 0)
        return false;
    const auto repaint = [this] {
        IMapSurface *surface = mGlobe ? static_cast<IMapSurface *>(mGlobe) : mCanvas;
        surface->invalidate(IMapSurface::Overlay, QStringLiteral("control-action"));
    };
    if (!mControlAction) {
        mControlAction = new ControlActionLabel(mCanvas);
        mCanvas->addOverlay(mControlAction);
        const auto clear = [this, repaint] {
            mControlAction->set({}, {}, {});
            repaint();
        };
        connect(mCanvas, &MapCanvas::canvasSRSChanged, this, clear);
        connect(mSelectionManager, &SelectionManager::selectionChanged, this,
                [this, clear](const QSet<SWMMObjectRef> &now) {
                    if (!mControlAction->link().isEmpty() &&
                        !now.contains(SWMMObjectRef(SWMMObjectRef::Link, mControlAction->link())))
                        clear();
                });
    }
    mSelectionManager->select(SWMMObjectRef(SWMMObjectRef::Link, link));
    // Beside the link's middle.
    const QPolygonF line = openswmmvis::history::engineObjectDescriber([engine] {
                               return engine;
                           }).geometry(QStringLiteral("link"), link);
    if (!line.isEmpty()) {
        const QPointF a = line[(line.size() - 1) / 2], b = line[line.size() / 2];
        const QPointF at = modelToCanvas()((a + b) / 2.0);
        mControlAction->set(link, QStringLiteral("%1: %2").arg(link, change),
                            QPointF(at.x(), -at.y()));
    }
    repaint();
    return true;
}

void SWMMVisProjectWindow::repositionCompareBar()
{
    if (!mCompareBar || !mCanvas)
        return;
    mCompareBar->setGeometry(0, 0, mCanvas->width(), mCompareBar->sizeHint().height());
    // Side by side, the right map lies over the canvas from its top: the bar stays over it.
    if (mSideBySide)
        mSideBySide->place(mCompareBar->isVisible() ? mCompareBar->height() : 0);
    mCompareBar->raise();
}

std::function<QPointF(const QPointF &)> SWMMVisProjectWindow::modelToCanvas() const
{
    // The model layer's own transform, so the overlay lies on the network as drawn.
    const QPointer<SWMMModelLayer> layer(mModelLayer);
    return [layer](const QPointF &p) {
        double x = p.x(), y = p.y();
        if (layer)
            layer->transformLayerToCanvas(p.x(), p.y(), x, y);
        return QPointF(x, y);
    };
}

void SWMMVisProjectWindow::zoomToModelRect(const QRectF &modelRect)
{
    // zoomToExtent frames it with a margin, a point with a small square, in 2D and 3D alike.
    const MapExtent native(modelRect.left(), modelRect.top(), modelRect.right(),
                           modelRect.bottom());
    mCanvas->zoomToExtent(mModelLayer ? mCanvas->extentInCanvasCRS(mModelLayer, native) : native);
}

void SWMMVisProjectWindow::repositionMeasurePanel()
{
    if (!mMeasurePanel || !mCanvas)
        return;
    const int margin = 8;
    const QSize sz = mMeasurePanel->sizeHint();
    const int x = (mCanvas->width() - sz.width()) / 2;
    const int y = mCanvas->height() - sz.height() - margin;
    mMeasurePanel->setGeometry(x, y, sz.width(), sz.height());
    mMeasurePanel->raise();
}

void SWMMVisProjectWindow::updateMeasureUnitCombo()
{
    if (!mMeasureUnitCombo || !mMeasureTool)
        return;

    QSignalBlocker blocker(mMeasureUnitCombo);
    mMeasureUnitCombo->clear();

    if (mMeasureTool->mode() == MeasureMode::Distance) {
        for (const QString &name : MeasurementUnitManager::distanceUnitNames())
            mMeasureUnitCombo->addItem(name);
        mMeasureUnitCombo->setCurrentIndex(static_cast<int>(mMeasureTool->distanceUnit()));
    } else {
        for (const QString &name : MeasurementUnitManager::areaUnitNames())
            mMeasureUnitCombo->addItem(name);
        mMeasureUnitCombo->setCurrentIndex(static_cast<int>(mMeasureTool->areaUnit()));
    }
}

// ---------------------------------------------------------------------------

void SWMMVisProjectWindow::closeEvent(QCloseEvent *event)
{
    // A modal prompt below runs a nested event loop; a re-entrant close
    // (e.g. app-quit walking the sub-windows while the prompt is open)
    // must not stack a second prompt.
    if (mClosePromptActive) {
        event->ignore();
        return;
    }

    // Editors with unapplied changes lose them when the project closes. Ask
    // first; an Apply then makes the project dirty, so the save prompt follows.
    if (mModelLayer) {
        mClosePromptActive = true;
        const bool proceed = openswmmvis::ui::resolveUnappliedChanges(
            mModelLayer, openswmmvis::ui::UnappliedAction::Close, this);
        mClosePromptActive = false;
        if (!proceed) {
            event->ignore();
            return;
        }
    }

    // Untitled projects live only in memory, so closing one always prompts
    // — even with zero edits, the whole project vanishes on close.
    if (mHasChanges || mUntitled) {
        mClosePromptActive = true;
        const auto promptGuard = qScopeGuard([this] { mClosePromptActive = false; });

        if (mUntitled) {
            QMessageBox box(this);
            box.setIcon(QMessageBox::Question);
            box.setWindowTitle(tr("Save project?"));
            box.setText(mHasChanges
                            ? tr("\"Untitled\" has never been saved and has unsaved changes.")
                            : tr("\"Untitled\" has never been saved."));
            box.setInformativeText(tr("Save it to a file, or discard it?"));
            QPushButton *saveAsBtn = box.addButton(tr("Save As…"), QMessageBox::AcceptRole);
            QPushButton *discardBtn = box.addButton(QMessageBox::Discard);
            box.addButton(QMessageBox::Cancel);
            box.setDefaultButton(saveAsBtn);
            box.exec();

            if (box.clickedButton() == saveAsBtn) {
                // Real Save As from the prompt — hand off to the main
                // window's shared path-picking flow (filter normalization,
                // last-filter memory). A canceled/failed dialog keeps the
                // window open.
                bool saved = false;
                if (auto *vis = qobject_cast<SWMMVis *>(window()))
                    saved = vis->saveProjectWindowAs(this);
                if (!saved) {
                    event->ignore();
                    return;
                }
            } else if (box.clickedButton() != discardBtn) {
                event->ignore(); // Cancel / Esc
                return;
            }
        } else {
            const QString name = QFileInfo(mModelLayer->modelFilePath()).baseName();
            QMessageBox::StandardButton btn = QMessageBox::question(
                this, tr("Save changes?"),
                tr("The model \"%1\" has unsaved changes. Save before closing?").arg(name),
                QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);

            if (btn == QMessageBox::Cancel) {
                event->ignore();
                return;
            }
            if (btn == QMessageBox::Save) {
                QString err;
                if (!save(&err)) {
                    QMessageBox::critical(this, tr("Save failed"), err);
                    event->ignore();
                    return;
                }
            }
        }
    }
    // Final commit point — emit before the Qt teardown chain runs so
    // observers (profile-plot dialog, etc.) can still touch our model
    // layer / canvas / results layers in their handlers.
    mClosing = true;
    if (mExtensionRegistry)
        mExtensionRegistry->beginClosing(extensionSessionId());
    emit aboutToClose();
    QMdiSubWindow::closeEvent(event);
}

void SWMMVisProjectWindow::changeEvent(QEvent *event)
{
    // NOTE: deliberately a pass-through. QMdiArea's TabbedView uses
    // Qt::WindowMinimized internally to hide inactive sub-windows —
    // blocking the minimize state causes every tab's content to stack on
    // top of the active one. There is no user-visible minimize affordance
    // in TabbedView anyway (tabs don't expose one), so denying minimize
    // is unnecessary.
    QMdiSubWindow::changeEvent(event);
}

void SWMMVisProjectWindow::activatePanTool()
{
    mCanvas->setActiveTool(mPanTool);
}
void SWMMVisProjectWindow::activateZoomInTool()
{
    mCanvas->setActiveTool(mZoomInTool);
}
void SWMMVisProjectWindow::activateZoomOutTool()
{
    mCanvas->setActiveTool(mZoomOutTool);
}
void SWMMVisProjectWindow::activateSelectTool()
{
    if (mCanvas->activeTool() == mSelectProfileTool && mSelectProfileTool)
        mSelectProfileTool->clearSelection();
    mCanvas->setActiveTool(mSelectTool);
}
void SWMMVisProjectWindow::activateSelectByPolygonTool()
{
    mCanvas->setActiveTool(mSelectPolygonTool);
}

void SWMMVisProjectWindow::activatePick2DCellsTool()
{
    if (!mPick2DCellsTool) {
        mPick2DCellsTool = new MapToolPick2DCells(mCanvas, mSelectionManager, this);
        // Forward the cellsPicked signal up to SWMMVis (parent path).
        QObject::connect(mPick2DCellsTool, &MapToolPick2DCells::cellsPicked, this,
                         &SWMMVisProjectWindow::pick2DCellsPicked);
    }
    mCanvas->setActiveTool(mPick2DCellsTool);
}

void SWMMVisProjectWindow::activateMeshSelectVertexTool()
{
    if (!mMeshSelectVertexTool) {
        mMeshSelectVertexTool = new MapToolMeshSelectVertex(mCanvas, mSelectionManager, this);
        QObject::connect(mMeshSelectVertexTool, &MapToolMeshSelectVertex::plotVertexSeriesRequested,
                         this, &SWMMVisProjectWindow::meshVertexSeriesRequested);
    }
    mCanvas->setActiveTool(mMeshSelectVertexTool);
}

void SWMMVisProjectWindow::activateMeshSelectEdgeTool()
{
    if (!mMeshSelectEdgeTool) {
        mMeshSelectEdgeTool = new MapToolMeshSelectEdge(mCanvas, mSelectionManager, this);
        QObject::connect(mMeshSelectEdgeTool, &MapToolMeshSelectEdge::plotEdgeFluxRequested, this,
                         &SWMMVisProjectWindow::meshEdgeFluxRequested);
        QObject::connect(mMeshSelectEdgeTool, &MapToolMeshSelectEdge::statusMessageChanged, this,
                         &SWMMVisProjectWindow::meshEdgeStatusMessage);
    }
    mCanvas->setActiveTool(mMeshSelectEdgeTool);
}
void SWMMVisProjectWindow::activateMeasureTool()
{
    if (mCanvas->activeTool() == mMeasureTool)
        mCanvas->setActiveTool(mSelectTool);
    else
        mCanvas->setActiveTool(mMeasureTool);
}
void SWMMVisProjectWindow::activateIdentifyTool()
{
    mCanvas->setActiveTool(mIdentifyTool);
}
void SWMMVisProjectWindow::activateSelectProfileTool()
{
    if (mCanvas->activeTool() == mSelectProfileTool)
        mCanvas->setActiveTool(mSelectTool);
    else
        mCanvas->setActiveTool(mSelectProfileTool);
}

void SWMMVisProjectWindow::activateMeshProfileTool()
{
    if (mMeshProfileTool && mCanvas->activeTool() == mMeshProfileTool) {
        mCanvas->setActiveTool(mSelectTool);
        return;
    }
    if (!mMeshProfileTool) {
        mMeshProfileTool = new MapToolMeshProfile(mCanvas, this);
        // Forward the finished polyline up to SWMMVis (parent path) on the
        // bed-only channel (US.A1).
        QObject::connect(mMeshProfileTool, &MapToolMeshProfile::profilePathTraced, this,
                         &SWMMVisProjectWindow::meshProfileTraced);
    }
    mCanvas->setActiveTool(mMeshProfileTool);
}

void SWMMVisProjectWindow::activateAnalysisMeshProfileTool()
{
    // Slice US.A1 — Analysis-toolbar 2D surface profile. A second, independent
    // MapToolMeshProfile so this tool's checked state tracks actionPlotProfile
    // while the mesh-toolbar tool tracks actionMeshProfile.
    if (mAnalysisMeshProfileTool && mCanvas->activeTool() == mAnalysisMeshProfileTool) {
        mCanvas->setActiveTool(mSelectTool);
        return;
    }
    if (!mAnalysisMeshProfileTool) {
        mAnalysisMeshProfileTool = new MapToolMeshProfile(mCanvas, this);
        QObject::connect(mAnalysisMeshProfileTool, &MapToolMeshProfile::profilePathTraced, this,
                         &SWMMVisProjectWindow::analysisMeshProfileTraced);
    }
    mCanvas->setActiveTool(mAnalysisMeshProfileTool);
}

void SWMMVisProjectWindow::activateTerrainProfileTool()
{
    // Terrain-toolbar DEM profile. MapToolMeshProfile only captures geometry
    // (it emits a scene polyline and never touches a layer), so it is reused
    // verbatim here; a third instance keeps this tool's checked state on
    // actionTerrainProfile, independent of the two mesh profile actions.
    if (mTerrainProfileTool && mCanvas->activeTool() == mTerrainProfileTool) {
        mCanvas->setActiveTool(mSelectTool);
        return;
    }
    if (!mTerrainProfileTool) {
        mTerrainProfileTool = new MapToolMeshProfile(mCanvas, this);
        QObject::connect(mTerrainProfileTool, &MapToolMeshProfile::profilePathTraced, this,
                         &SWMMVisProjectWindow::terrainProfileTraced);
    }
    mCanvas->setActiveTool(mTerrainProfileTool);
}

bool SWMMVisProjectWindow::hasModelLayer() const
{
    if (!mCanvas)
        return false;
    for (OpenSWMMVisLayer *l : mCanvas->layers())
        if (qobject_cast<SWMMModelLayer *>(l))
            return true;
    return false;
}

bool SWMMVisProjectWindow::hasMeshLayer() const
{
    if (!mCanvas)
        return false;
    for (OpenSWMMVisLayer *l : mCanvas->layers())
        if (qobject_cast<SWMM2DMeshLayer *>(l))
            return true;
    return false;
}
void SWMMVisProjectWindow::activateAddJunctionTool()
{
    mCanvas->setActiveTool(mAddJunctionTool);
}
void SWMMVisProjectWindow::activateAddVirtualJunctionTool()
{
    mCanvas->setActiveTool(mAddVirtualJunctionTool);
}
void SWMMVisProjectWindow::activateAddInletJunctionTool()
{
    mCanvas->setActiveTool(mAddInletJunctionTool);
}
void SWMMVisProjectWindow::activateAddOutfallTool()
{
    mCanvas->setActiveTool(mAddOutfallTool);
}
void SWMMVisProjectWindow::activateAddStorageTool()
{
    mCanvas->setActiveTool(mAddStorageTool);
}
void SWMMVisProjectWindow::activateAddDividerTool()
{
    mCanvas->setActiveTool(mAddDividerTool);
}
void SWMMVisProjectWindow::activateAddConduitTool()
{
    mCanvas->setActiveTool(mAddConduitTool);
}
void SWMMVisProjectWindow::activateAddPumpTool()
{
    mCanvas->setActiveTool(mAddPumpTool);
}
void SWMMVisProjectWindow::activateAddOrificeTool()
{
    mCanvas->setActiveTool(mAddOrificeTool);
}
void SWMMVisProjectWindow::activateAddWeirTool()
{
    mCanvas->setActiveTool(mAddWeirTool);
}
void SWMMVisProjectWindow::activateAddOutletTool()
{
    mCanvas->setActiveTool(mAddOutletTool);
}
void SWMMVisProjectWindow::activateAddGageTool()
{
    mCanvas->setActiveTool(mAddGageTool);
}
void SWMMVisProjectWindow::activateAddSubcatchmentTool()
{
    mCanvas->setActiveTool(mAddSubcatchTool);
}
void SWMMVisProjectWindow::activateAddTextTool()
{
    TextLayersDialog dlg(mCanvas, ensureAnnotationLayer(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    mAnnotationLayer = dlg.selectedLayer();
    if (!mAnnotationLayer)
        return;
    mAnnotationLayer->setVisible(true);
    setEditSessionActive(true);
    if (!mAddTextTool) {
        mAddTextTool = new OpenSWMMVisMapToolAddText(mCanvas, mAnnotationLayer, this);
        connect(this, &SWMMVisProjectWindow::editSessionChanged, this, [this](bool active) {
            if (!active && mCanvas->activeTool() == mAddTextTool)
                mCanvas->setActiveTool(mSelectTool);
        });
    }
    mAddTextTool->setLayer(mAnnotationLayer);
    mCanvas->setActiveTool(mAddTextTool);
}

OpenSWMMVisAnnotationLayer *SWMMVisProjectWindow::ensureAnnotationLayer()
{
    if (mAnnotationLayer && mCanvas->layers().contains(mAnnotationLayer))
        return mAnnotationLayer;
    for (auto *base : mCanvas->layers())
        if (auto *layer = qobject_cast<OpenSWMMVisAnnotationLayer *>(base)) {
            mAnnotationLayer = layer;
            return layer;
        }
    mAnnotationLayer = new OpenSWMMVisAnnotationLayer(tr("Text"));
    mAnnotationLayer->setParent(mCanvas);
    if (mCanvas->canvasSRS())
        mAnnotationLayer->setSRS(new SpatialReferenceSystem(*mCanvas->canvasSRS()), true);
    mCanvas->addLayer(mAnnotationLayer, false);
    return mAnnotationLayer;
}

void SWMMVisProjectWindow::zoomToFullExtent()
{
    mCanvas->zoomToFullExtent();
    // 3D globe viewer P2.4: the 3D Scene frames what the canvas framed.
    if (mGlobe && mGlobe->isShownOverCanvas())
        mGlobe->setExtent(mCanvas->extent());
}

SWMMVisProjectWindow::MapRenderer SWMMVisProjectWindow::defaultMapRenderer()
{
    return qEnvironmentVariable("SWMMVIS_MAP_RENDERER")
                       .trimmed()
                       .compare(QLatin1String("2d"), Qt::CaseInsensitive) == 0
               ? MapRenderer::Canvas2D
               : MapRenderer::Scene3D;
}

void SWMMVisProjectWindow::setMapRenderer(MapRenderer renderer)
{
    if (renderer == MapRenderer::Scene3D && !mGlobe) {
        mGlobe = new openswmmvis::scene::GlobeView(mCanvas);
        // The status bar and every canvas listener read the cursor's position from the canvas.
        connect(mGlobe->notifier(), &MapSurfaceNotifier::cursorPositionChanged, mCanvas,
                &MapCanvas::cursorPositionChanged);
        mGlobe->setUnitSystem(mUnits);
        mGlobe->setTerrainDisplay(mTerrainDisplay);
    }
    const bool changed = renderer != mMapRenderer;
    mMapRenderer = renderer;
    if (mGlobe)
        mGlobe->setShownOverCanvas(renderer == MapRenderer::Scene3D);
    if (changed)
        emit mapRendererChanged(renderer);
}

QHash<OpenSWMMVisMapTool *, QString> SWMMVisProjectWindow::toolActionKeys() const
{
    QHash<OpenSWMMVisMapTool *, QString> keys = {
        {mPanTool, QStringLiteral("actionPan")},
        {mZoomInTool, QStringLiteral("actionZoomIn")},
        {mZoomOutTool, QStringLiteral("actionZoomOut")},
        {mSelectTool, QStringLiteral("actionSelect")},
        {mSelectPolygonTool, QStringLiteral("actionSelectByPolygon")},
        {mMeasureTool, QStringLiteral("actionMeasure")},
        {mIdentifyTool, QStringLiteral("actionIdentify")},
        {mSelectProfileTool, QStringLiteral("actionPlotProfile")},
        {mAddJunctionTool, QStringLiteral("actionAddJunction")},
        {mAddVirtualJunctionTool, QStringLiteral("actionAddVirtualJunction")},
        {mAddInletJunctionTool, QStringLiteral("actionAddInletJunction")},
        {mAddOutfallTool, QStringLiteral("actionAddOutfall")},
        {mAddStorageTool, QStringLiteral("actionAddStorage")},
        {mAddLidTool, QStringLiteral("actionAddLidNode")},
        {mAddDividerTool, QStringLiteral("actionAddFlowDivider")},
        {mAddConduitTool, QStringLiteral("actionAddPipe")},
        {mAddPumpTool, QStringLiteral("actionAddPump")},
        {mAddOrificeTool, QStringLiteral("actionAddOrifice")},
        {mAddWeirTool, QStringLiteral("actionAddWeir")},
        {mAddOutletTool, QStringLiteral("actionAddOutlet")},
        {mAddGageTool, QStringLiteral("actionRainGauge")},
        {mAddSubcatchTool, QStringLiteral("actionAddSubcatchment")},
        // Lazy tools — null entries are tolerated by the caller's `if (tool)`
        // guards; the key reservation keeps the action's checkable state
        // tracked once the tool first instantiates.
        {mAddTextTool, QStringLiteral("actionAddText")},
        {mPick2DCellsTool, QStringLiteral("actionPick2DCells")},
        {mMeshProfileTool, QStringLiteral("actionMeshProfile")},
        // Analysis "Plot 2D Profile" — its own action since the 1D / 2D
        // profile entries were split apart.
        {mAnalysisMeshProfileTool, QStringLiteral("actionPlotProfile2D")},
        // Terrain-toolbar DEM profile-trace — its own action, so picking Select
        // (or any other canvas tool) unchecks it like the mesh variants.
        {mTerrainProfileTool, QStringLiteral("actionTerrainProfile")},
        // Step G — mesh-toolbar vertex/edge selectors join the canvas-level
        // active-tool radio so the general-purpose Select / 2D-cells picks
        // visually uncheck them (and vice versa). objectNames come from
        // MeshEditingToolbar::ctor.
        {mMeshSelectVertexTool, QStringLiteral("actionMeshSelectVertex")},
        {mMeshSelectEdgeTool, QStringLiteral("actionMeshSelectEdge")},
    };
    // Feature tools: the main window makes them on first use, as children of this window. Once
    // made they join the radio, so picking any other tool unchecks them on the ribbon and the
    // map tool wheel alike.
    const auto add = [this, &keys](auto *tool, const char *action) {
        if (tool)
            keys.insert(tool, QLatin1String(action));
    };
    const auto mine = Qt::FindDirectChildrenOnly;
    add(findChild<OpenSWMMVisMapToolDrawPoint *>(QString(), mine), "actionFeatureDrawPoint");
    add(findChild<OpenSWMMVisMapToolDrawLine *>(QString(), mine), "actionFeatureDrawLine");
    add(findChild<OpenSWMMVisMapToolDrawPolygon *>(QString(), mine), "actionFeatureDrawPolygon");
    add(findChild<OpenSWMMVisMapToolAddPart *>(QString(), mine), "actionFeatureAddPart");
    add(findChild<OpenSWMMVisMapToolAddHole *>(QString(), mine), "actionFeatureAddHole");
    add(findChild<OpenSWMMVisMapToolEditFeatureVertex *>(QString(), mine),
        "actionFeatureEditVertex");
    add(findChild<OpenSWMMVisMapToolMoveFeature *>(QString(), mine), "actionFeatureMove");
    return keys;
}

void SWMMVisProjectWindow::setEngineVersion(const QString &version, bool markDirty)
{
    if (mEngineVersion == version)
        return;
    mEngineVersion = version;
    if (markDirty)
        setHasChanges(true);
}

// ── Terrain editing ───────────────────────────────────────────────────────────

QString SWMMVisProjectWindow::activeTerrainLayerPath() const
{
    return mActiveTerrain ? mActiveTerrain->filePath() : QString();
}

SWMMResultsLayer *SWMMVisProjectWindow::activeResultsLayer() const
{
    return mActiveResultsLayer;
}

SWMM2DResultsLayer *SWMMVisProjectWindow::active2DResultsLayer() const
{
    return mActive2DResultsLayer;
}

void SWMMVisProjectWindow::setActiveResultsLayer(SWMMResultsLayer *layer)
{
    // Reject a layer that isn't on this window's canvas (defensive — a stale
    // pointer from another tab must never become this tab's active layer).
    if (layer && (!mCanvas || !mCanvas->layers().contains(layer)))
        return;
    if (mActiveResultsLayer == layer)
        return;
    mActiveResultsLayer = layer;
    emit activeResultsLayerChanged(layer);
}

void SWMMVisProjectWindow::setActive2DResultsLayer(SWMM2DResultsLayer *layer)
{
    if (layer && (!mCanvas || !mCanvas->layers().contains(layer)))
        return;
    if (mActive2DResultsLayer == layer)
        return;
    mActive2DResultsLayer = layer;

    // Re-point the 2D cell-pick tool so graphical analysis selection targets
    // the active layer rather than the first-found one.
    if (mPick2DCellsTool)
        mPick2DCellsTool->setTargetLayer(layer);

    // Move the cell highlight to the newly-active layer (and clear it off any
    // other 2D results layer).
    refreshActive2DCellHighlight();

    emit active2DResultsLayerChanged(layer);
}

void SWMMVisProjectWindow::refreshActive2DCellHighlight()
{
    if (!mCanvas)
        return;

    // Collect the currently-selected MeshCell triangle indices.
    QSet<int> cellSet;
    if (mSelectionManager) {
        for (const SWMMObjectRef &ref : mSelectionManager->selection()) {
            if (ref.objectType != SWMMObjectRef::MeshCell)
                continue;
            QString lk;
            int tri = -1;
            if (mesh::MeshObjectRef::parseCell(ref, &lk, &tri) && tri >= 0)
                cellSet.insert(tri);
        }
    }

    // Apply the highlight to the active 2D results layer only; clear every
    // other 2D results layer so a stale highlight never lingers on a
    // de-activated run (fixes the old unkeyed push-to-all-layers behavior).
    for (OpenSWMMVisLayer *l : mCanvas->layers()) {
        auto *res = qobject_cast<SWMM2DResultsLayer *>(l);
        if (!res)
            continue;
        if (res == mActive2DResultsLayer)
            res->highlightCells(cellSet);
        else
            res->highlightCells({});
    }
}

void SWMMVisProjectWindow::setActiveTerrain(GISRasterLayer *layer, bool markDirty)
{
    if (mActiveTerrain == layer)
        return;
    mActiveTerrain = layer;

    // Propagate to every add-node and add-link tool (include vertical factor).
    const auto nodeTools = {mAddJunctionTool, mAddOutfallTool, mAddStorageTool, mAddLidTool,
                            mAddDividerTool};
    for (auto *t : nodeTools)
        if (t)
            t->setTerrain(layer, mTerrainNodeOffset, mTerrainVertFactor);

    const auto linkTools = {mAddConduitTool, mAddPumpTool, mAddOrificeTool, mAddWeirTool,
                            mAddOutletTool};
    for (auto *t : linkTools)
        if (t)
            t->setTerrain(layer, mTerrainLinkOffset, mTerrainVertFactor);

    // Reset Z readout when terrain is cleared.
    if (!layer && mCanvas)
        mCanvas->setTerrainElevation({});

    syncTerrainDisplaySource();
    emit activeTerrainChanged(layer);
    if (markDirty)
        setHasChanges(true);
}

void SWMMVisProjectWindow::setTerrainNodeOffset(double offset)
{
    if (mTerrainNodeOffset == offset)
        return;
    mTerrainNodeOffset = offset;

    const auto nodeTools = {mAddJunctionTool, mAddOutfallTool, mAddStorageTool, mAddLidTool,
                            mAddDividerTool};
    for (auto *t : nodeTools)
        if (t)
            t->setTerrain(mActiveTerrain, offset, mTerrainVertFactor);

    setHasChanges(true);
}

void SWMMVisProjectWindow::setTerrainLinkOffset(double offset)
{
    if (mTerrainLinkOffset == offset)
        return;
    mTerrainLinkOffset = offset;

    const auto linkTools = {mAddConduitTool, mAddPumpTool, mAddOrificeTool, mAddWeirTool,
                            mAddOutletTool};
    for (auto *t : linkTools)
        if (t)
            t->setTerrain(mActiveTerrain, offset, mTerrainVertFactor);

    setHasChanges(true);
}

void SWMMVisProjectWindow::setTerrainVerticalUnit(const QString &unit, bool markDirty)
{
    const QString newUnit = unit.isEmpty() ? QStringLiteral("m") : unit;

    // Recompute conversion factor: rasterUnit → modelUnit. Must happen even
    // when the unit string is unchanged because the project-construction
    // default (`mTerrainVertFactor = 1.0`) doesn't reflect the model's
    // FLOW_UNITS — so the first DEM selection in a US-customary project
    // would otherwise display raw meters labeled as feet until the user
    // manually toggled the unit combo.
    const double rasterToSI = (newUnit == QLatin1String("ft")) ? swmmunits::kFtToM : 1.0;
    const double modelToSI = mUnits->isSI() ? 1.0 : swmmunits::kFtToM;
    const double newFactor = rasterToSI / modelToSI;

    if (mTerrainVertUnit == newUnit && mTerrainVertFactor == newFactor)
        return;

    const bool unitChanged = mTerrainVertUnit != newUnit;
    mTerrainVertUnit = newUnit;
    mTerrainVertFactor = newFactor;

    // Canvas label shows the model unit since Z is converted before display.
    if (mCanvas)
        mCanvas->setTerrainUnit(mUnits->depthLabel());

    // Propagate the new factor to map tools (offset stays in model units;
    // the raw Z is multiplied by this factor before adding the offset).
    const auto nodeTools = {mAddJunctionTool, mAddOutfallTool, mAddStorageTool, mAddLidTool,
                            mAddDividerTool};
    for (auto *t : nodeTools)
        if (t)
            t->setTerrain(mActiveTerrain, mTerrainNodeOffset, mTerrainVertFactor);

    const auto linkTools = {mAddConduitTool, mAddPumpTool, mAddOrificeTool, mAddWeirTool,
                            mAddOutletTool};
    for (auto *t : linkTools)
        if (t)
            t->setTerrain(mActiveTerrain, mTerrainLinkOffset, mTerrainVertFactor);

    // Vertical-unit change also affects the conversion factor profile
    // dialogs need — re-fire activeTerrainChanged so they re-sample.
    syncTerrainDisplaySource();
    emit activeTerrainChanged(mActiveTerrain);
    if (unitChanged)
        emit terrainVerticalUnitChanged(newUnit);
    if (markDirty)
        setHasChanges(true);
}

void SWMMVisProjectWindow::syncTerrainDisplaySource()
{
    openswmmvis::scene::TerrainSource source;
    if (mActiveTerrain) {
        source.path = mActiveTerrain->filePath();
        source.band = 1;
        source.metersPerUnit = mTerrainVertUnit == QLatin1String("ft") ? swmmunits::kFtToM : 1.0;
        source.name = mActiveTerrain->name();
    }
    mTerrainDisplay->setSource(source);
}

void SWMMVisProjectWindow::offerOnlineTerrain()
{
    mOnlineTerrainOffered = true;
    syncOnlineTerrain();
}

void SWMMVisProjectWindow::syncOnlineTerrain()
{
    using openswmmvis::scene::OnlineUse;
    if (!mOnlineTerrainOffered)
        return;
    const PreferencesManager *prefs = PreferencesManager::instance();
    OnlineUse use = prefs->onlineTerrainDeclined() ? OnlineUse::Off : OnlineUse::Ask;
    if (prefs->onlineTerrain() == PreferencesManager::OnlineTerrain::Always)
        use = OnlineUse::Always;
    else if (prefs->onlineTerrain() == PreferencesManager::OnlineTerrain::Never)
        use = OnlineUse::Never;
    mTerrainDisplay->setOnlineUse(use);
}

void SWMMVisProjectWindow::syncGroundChoices()
{
    QList<openswmmvis::scene::TerrainChoice> terrains;
    bool mesh = false;
    for (const OpenSWMMVisLayer *layer : mCanvas->layers()) {
        if (const auto *raster = qobject_cast<const GISRasterLayer *>(layer))
            terrains.append({raster->name(), raster->filePath()});
        else if (qobject_cast<const SWMM2DMeshLayer *>(layer) ||
                 qobject_cast<const SWMM2DResultsLayer *>(layer))
            mesh = true;
    }
    mTerrainDisplay->setTerrainChoices(terrains);
    mTerrainDisplay->setMeshAvailable(mesh);
}

void SWMMVisProjectWindow::chooseTerrainByPath(const QString &path)
{
    for (OpenSWMMVisLayer *layer : mCanvas->layers()) {
        auto *raster = qobject_cast<GISRasterLayer *>(layer);
        if (!raster || raster->filePath() != path)
            continue;
        // The unit first: the Terrain tab then follows the new terrain with its unit in place.
        setTerrainVerticalUnit(raster->detectVerticalUnit());
        setActiveTerrain(raster);
        return;
    }
}

void SWMMVisProjectWindow::restoreTerrainState(const QString &absoluteLayerPath, double nodeOffset,
                                               double linkOffset, const QString &vertUnit)
{
    mTerrainNodeOffset = nodeOffset;
    mTerrainLinkOffset = linkOffset;

    // Match the saved path against currently loaded raster layers.
    GISRasterLayer *found = nullptr;
    if (!absoluteLayerPath.isEmpty() && mCanvas) {
        for (OpenSWMMVisLayer *l : mCanvas->layers()) {
            auto *raster = qobject_cast<GISRasterLayer *>(l);
            if (raster && raster->filePath() == absoluteLayerPath) {
                found = raster;
                break;
            }
        }
    }

    setActiveTerrain(found, false);

    // Restore or auto-detect vertical unit.
    const QString unit =
        vertUnit.isEmpty() ? (found ? found->detectVerticalUnit() : QStringLiteral("m")) : vertUnit;
    setTerrainVerticalUnit(unit, false);

    mAwaitedTerrain =
        !found && QFileInfo::exists(absoluteLayerPath) ? absoluteLayerPath : QString();
    mAwaitedTerrainUnit = vertUnit;
}

void SWMMVisProjectWindow::takeAwaitedTerrain()
{
    if (mAwaitedTerrain.isEmpty())
        return;
    for (OpenSWMMVisLayer *layer : mCanvas->layers()) {
        auto *raster = qobject_cast<GISRasterLayer *>(layer);
        if (!raster || raster->filePath() != mAwaitedTerrain)
            continue;
        mAwaitedTerrain.clear();
        // The unit first, as chooseTerrainByPath() does. The Terrain tab may have taken this
        // raster already, with the unit it detects: the saved unit wins.
        setTerrainVerticalUnit(mAwaitedTerrainUnit.isEmpty() ? raster->detectVerticalUnit()
                                                             : mAwaitedTerrainUnit,
                               false);
        setActiveTerrain(raster, false);
        return;
    }
}

void SWMMVisProjectWindow::activateAddLidTool()
{
    if (!mModelLayer || !mModelLayer->engine())
        return;
    auto eng = mModelLayer->engine();
    QStringList controls;
    for (int i = 0; i < swmm_lid_count(eng); ++i) {
        int type = -1;
        swmm_lid_get_type(eng, i, &type);
        if (type == 0 || type == 1 || type == 3 || type == 4 || type == 8)
            controls.append(QString::fromUtf8(swmm_lid_id(eng, i)));
    }
    if (controls.isEmpty()) {
        QMessageBox::information(
            this, tr("Add LID Node"),
            tr("Create an LID control in the LID Controls editor first. Choose Storage Node to define any number of ordered layers."));
        return;
    }
    bool ok = false;
    const auto control =
        QInputDialog::getItem(this, tr("Add LID Node"), tr("LID control"), controls, 0, false, &ok);
    if (!ok)
        return;
    mAddLidTool->setLidControl(control);
    mCanvas->setActiveTool(mAddLidTool);
}
