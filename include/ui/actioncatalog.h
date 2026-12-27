#ifndef ACTIONCATALOG_H
#define ACTIONCATALOG_H

/**
 * @file      actioncatalog.h
 * @brief     UI redesign P1 — the action catalog: one data table describing every main-window
 *            capability.
 *
 * UI redesign P1 — the action catalog: one data table describing every
 * main-window capability. Follows the swmmvis_hydration_audit.h idiom:
 * a pure constexpr table with zero widget dependencies so headless tests
 * can audit it, while ActionRegistry consumes it at runtime to adopt the
 * existing QAction objects (never re-creating them — object identity,
 * objectName-keyed tool sync, and saved window state all keep working).
 *
 * Field semantics:
 *  - id:              stable dotted identifier ("file.new"). QSettings
 *                     shortcut overrides and the command palette key off
 *                     this, so ids are append-only; never repurpose one.
 *  - objectName:      the QAction objectName the registry adopts. Every
 *                     entry names an action that exists by the end of the
 *                     SWMMVis constructor.
 *  - category:        human grouping for the palette / shortcut editor.
 *  - defaultShortcut: "" = none; "std:Name" = QKeySequence::StandardKey
 *                     (platform-correct bindings); anything else is a
 *                     portable QKeySequence string (Ctrl maps to Cmd on
 *                     macOS at runtime).
 *  - icon:            ":/swmmvis/<alias>" qrc alias (without the prefix)
 *                     rendered through the theme-aware IconFactory;
 *                     "" = the action keeps whatever icon it already has.
 *  - tab:             where the action's ONE toolbar face lives: a compact-
 *                     toolbar tab id, "strip" for the right end of the tab
 *                     strip (Undo, Redo, command palette), "maptools" for the
 *                     core of the map tool wheel on every map, "playback" for
 *                     the playback strip above the status bar, or "" for
 *                     menu/palette only. The tool wheel also mirrors ribbon
 *                     commands; a mirror is not the action's home.
 *                     test_ribbon_organization compares it with the mounted
 *                     ribbon, so a regrouping must update it.
 *  - menuPath:        canonical menu location (documentation + menubar
 *                     audit; "/" separates submenu levels).
 *  - tags:            behavior bits, see ActionTag.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include <iterator>

namespace openswmmvis::ui
{

enum ActionTag : unsigned {
    NoTags = 0u,
    /// Enabled only while a project is open (applyProjectOpenToActions set).
    RequiresProject = 1u << 0,
    /// Enabled only during an explicit edit session (applyEditSessionToActions set).
    RequiresEditSession = 1u << 1,
    /// Belongs to the contextual Mesh 2D surface.
    Contextual2D = 1u << 2,
};

struct ActionCatalogEntry {
    const char *id;
    const char *objectName;
    const char *category;
    const char *defaultShortcut;
    const char *icon;
    const char *tab;
    const char *menuPath;
    unsigned tags;
};

inline constexpr ActionCatalogEntry kActionCatalog[] = {
    // ── File ────────────────────────────────────────────────────────────
    {"file.new", "actionNew", "File", "std:New", "New", "home", "File", NoTags},
    {"file.open", "actionOpen", "File", "std:Open", "Open", "home", "File", NoTags},
    // Model tabs have no close button; this is how the current tab closes from the keyboard.
    {"file.close", "actionClose", "File", "std:Close", "", "", "File", NoTags},
    {"file.save", "actionSave", "File", "std:Save", "Save", "home", "File", NoTags},
    {"file.saveAs", "actionSaveAs", "File", "std:SaveAs", "SaveAs", "home", "File", NoTags},
    {"file.exportMap", "actionExportMap", "File", "", "ExportMap", "home", "File", NoTags},
    {"file.exportProject", "actionExportProject", "File", "", "ExportProject", "", "File", NoTags},
    {"file.print", "actionPrint", "File", "std:Print", "Print", "", "File", NoTags},
    {"file.clearRecent", "actionClearRecentFiles", "File", "", "ClearRecent", "",
     "File/Open Recent", NoTags},
    // Literal Ctrl+, (not std:Preferences): the offscreen QPA's platform
    // theme resolves that StandardKey to nothing, and Ctrl+, is the
    // convention on every platform anyway (Cmd+, on macOS via Qt::CTRL).
    {"app.preferences", "actionSettings", "Application", "Ctrl+,", "Settings", "", "Tools", NoTags},
    // Literal Ctrl+Q for the same offscreen-theme reason as app.preferences.
    {"app.quit", "actionExit", "Application", "Ctrl+Q", "Exit", "", "File", NoTags},

    // ── Edit / selection ────────────────────────────────────────────────
    {"edit.undo", "actionUndo", "Edit", "std:Undo", "Undo", "strip", "Edit", NoTags},
    {"edit.redo", "actionRedo", "Edit", "std:Redo", "Redo", "strip", "Edit", NoTags},
    {"edit.copy", "actionCopy", "Edit", "std:Copy", "Copy", "home", "Edit", NoTags},
    {"find.search", "actionSearch", "Edit", "std:Find", "Search", "home", "Edit", NoTags},
    {"edit.editExisting", "actionEditExisting", "Edit", "Ctrl+E", "SelectEdit", "model", "Edit",
     NoTags},
    {"select.invert", "actionInvertSelection", "Edit", "", "InvertSelection", "home", "Edit",
     NoTags},
    {"select.byLocation", "actionSelectByLocation", "Edit", "", "SelectByLocation", "home", "Edit",
     RequiresProject},
    {"select.upstream", "actionSelectUpstream", "Edit", "", "SelectUpstream", "home", "Edit",
     NoTags},
    {"select.downstream", "actionSelectDownstream", "Edit", "", "SelectDownstream", "home", "Edit",
     NoTags},

    // ── Map navigation / tools ──────────────────────────────────────────
    {"map.pan", "actionPan", "Map", "", "Move", "home", "View", NoTags},
    {"map.zoomIn", "actionZoomIn", "Map", "std:ZoomIn", "ZoomIn", "home", "View", NoTags},
    {"map.zoomOut", "actionZoomOut", "Map", "std:ZoomOut", "ZoomOut", "home", "View", NoTags},
    {"map.zoomExtent", "actionZoomExtent", "Map", "Ctrl+Shift+F", "Extent", "home", "View", NoTags},
    {"map.zoomToSelection", "actionZoomToSelection", "Map", "Ctrl+Shift+J", "ZoomToSelection",
     "home", "View", NoTags},
    {"map.select", "actionSelect", "Map", "", "Select", "home", "Edit", NoTags},
    {"map.selectByPolygon", "actionSelectByPolygon", "Map", "", "SelectByPolygon", "maptools",
     "Edit", NoTags},
    {"map.measure", "actionMeasure", "Map", "Ctrl+Shift+M", "Ruler", "home", "View", NoTags},
    {"map.identify", "actionIdentify", "Map", "", "Identify", "home", "View", NoTags},

    // ── Model authoring (enabled while a project is open) ───────────────
    {"model.addJunction", "actionAddJunction", "Model", "", "Junction", "model", "Model/Add Node",
     RequiresProject},
    {"model.addVirtualJunction", "actionAddVirtualJunction", "Model", "", "VirtualJunction",
     "model", "Model/Add Node", RequiresProject},
    {"model.addJunctionSplit", "actionAddJunctionSplit", "Model", "", "JunctionSplit", "model",
     "Model/Add Node", RequiresProject},
    {"model.addInletJunction", "actionAddInletJunction", "Model", "", "InletJunction", "model",
     "Model/Add Node", RequiresProject},
    {"model.addOutfall", "actionAddOutfall", "Model", "", "Outfall", "model", "Model/Add Node",
     RequiresProject},
    {"model.addFlowDivider", "actionAddFlowDivider", "Model", "", "Divider", "model",
     "Model/Add Node", RequiresProject},
    {"model.addLidNode", "actionAddLidNode", "Model", "", "LidNode", "model", "Model/Add Node",
     RequiresProject},
    {"model.addStorage", "actionAddStorage", "Model", "", "Storage", "model", "Model/Add Node",
     RequiresProject},
    {"model.addPipe", "actionAddPipe", "Model", "", "Polyline", "model", "Model/Add Link",
     RequiresProject},
    {"model.addPump", "actionAddPump", "Model", "", "Pump", "model", "Model/Add Link",
     RequiresProject},
    {"model.addOrifice", "actionAddOrifice", "Model", "", "Orifice", "model", "Model/Add Link",
     RequiresProject},
    {"model.addWeir", "actionAddWeir", "Model", "", "Weir", "model", "Model/Add Link",
     RequiresProject},
    {"model.addOutlet", "actionAddOutlet", "Model", "", "Outlet", "model", "Model/Add Link",
     RequiresProject},
    {"model.addSubcatchment", "actionAddSubcatchment", "Model", "", "Subcatchment", "model",
     "Model", RequiresProject},
    {"model.addRainGage", "actionRainGauge", "Model", "", "Rainfall", "model", "Model",
     RequiresProject},
    {"model.addText", "actionAddText", "Model", "", "Text", "data", "Model", RequiresProject},
    {"model.importFeatureLayer", "actionImportFeatureLayer", "Model", "", "ImportGIS", "data",
     "Model", NoTags},
    {"model.assignRainGages", "actionAssignRainGages", "Model", "", "AssignRainGages", "model",
     "Model", RequiresProject},
    {"model.simulationOptions", "actionOptions", "Model", "", "Options", "home", "Model", NoTags},
    {"model.userFlags", "actionUserFlags", "Model", "", "UserFlags", "data", "Model", NoTags},
    {"model.editReactionSystem", "actionEditReactionSystem", "Model", "", "ReactionSystem", "data",
     "Model", NoTags},
    {"model.editHeatConfig", "actionEditHeatConfig", "Model", "", "HeatConfig", "data", "Model",
     NoTags},
    {"model.editInitialQuality", "actionEditInitialQuality", "Model", "", "Droplet", "data",
     "Model", NoTags},
    {"model.editWaterAgeSources", "actionEditWaterAgeSources", "Model", "", "TimeCursor", "data",
     "Model", NoTags},
    {"model.projectCrs", "actionSetProjectCRS", "Model", "", "ProjectCRS", "data", "Model", NoTags},
    {"model.generateMesh", "actionGenerateMesh", "Model", "", "CreateMesh", "model", "Model",
     NoTags},
    {"model.burnChannels", "actionBurnChannels", "Mesh 2D", "", "BurnChannels", "mesh2d",
     "Model/Mesh", Contextual2D},

    // ── Feature layers (user-drawn GeoPackage-backed vector layers;
    //    MESH_DIALOG_TABS_AND_FEATURE_LAYERS_PLAN §5.1) ─────────────────
    // RequiresProject: every one of these writes into the project's own
    // .features.gpkg, which is derived from the model path, so none of them
    // means anything before a project is open.
    {"features.newLayer", "actionNewFeatureLayer", "Features", "", "NewFeatureLayer", "features",
     "Model/Feature Layers", RequiresProject},
    // Edit mode gates the seven tools and the attribute grid, the way a GIS
    // package does: nothing on a feature layer is mutable until it is on.
    {"features.editMode", "actionFeatureEditMode", "Features", "", "Edit", "features",
     "Model/Feature Layers", RequiresProject},
    {"features.delete", "actionFeatureDelete", "Features", "Del", "Delete", "features",
     "Model/Feature Layers", RequiresProject},
    {"features.drawPoint", "actionFeatureDrawPoint", "Features", "", "Node", "features",
     "Model/Feature Layers", RequiresProject},
    {"features.drawLine", "actionFeatureDrawLine", "Features", "", "FeatureLine", "features",
     "Model/Feature Layers", RequiresProject},
    {"features.drawPolygon", "actionFeatureDrawPolygon", "Features", "", "Polygon", "features",
     "Model/Feature Layers", RequiresProject},
    {"features.addPart", "actionFeatureAddPart", "Features", "", "Add", "features",
     "Model/Feature Layers", RequiresProject},
    {"features.addHole", "actionFeatureAddHole", "Features", "", "Clear", "features",
     "Model/Feature Layers", RequiresProject},
    {"features.editVertex", "actionFeatureEditVertex", "Features", "", "InsertVertex", "features",
     "Model/Feature Layers", RequiresProject},
    {"features.moveFeature", "actionFeatureMove", "Features", "", "FeatureMove", "features",
     "Model/Feature Layers", RequiresProject},

    // ── Climatology ─────────────────────────────────────────────────────
    {"climate.temperature", "actionTemperature", "Climate", "", "Thermometer", "model",
     "Model/Climate", NoTags},
    {"climate.evaporation", "actionEvaporation", "Climate", "", "Evaporation", "model",
     "Model/Climate", NoTags},
    {"climate.wind", "actionWind", "Climate", "", "Wind", "model", "Model/Climate", NoTags},
    {"climate.snow", "actionSnow", "Climate", "", "Snow", "model", "Model/Climate", NoTags},
    {"climate.solarRadiation", "actionSolarRadiation", "Climate", "", "Sun", "model",
     "Model/Climate", NoTags},
    {"climate.frozenGround", "actionFrozenGround", "Climate", "", "FrozenGround", "model",
     "Model/Climate", NoTags},

    // ── Data objects (programmatic Data menu; objectNames assigned at
    //    creation in initializeMenus) ─────────────────────────────────────
    {"data.newTimeSeries", "actionNewTimeSeries", "Data", "", "AddTimeSeries", "data",
     "Model/Data Objects", NoTags},
    {"data.newCurve", "actionNewCurve", "Data", "", "AddCurve", "data", "Model/Data Objects",
     NoTags},
    {"data.newPattern", "actionNewPattern", "Data", "", "AddPattern", "data", "Model/Data Objects",
     NoTags},
    {"data.newLidControl", "actionNewLidControl", "Data", "", "LidControl", "data",
     "Model/Data Objects", NoTags},
    {"data.newPollutant", "actionNewPollutant", "Data", "", "Pollutant", "data",
     "Model/Data Objects", NoTags},
    {"data.newLandUse", "actionNewLandUse", "Data", "", "LandUse", "data", "Model/Data Objects",
     NoTags},
    {"data.newAquifer", "actionNewAquifer", "Data", "", "Aquifer", "data", "Model/Data Objects",
     NoTags},
    {"data.newSnowpack", "actionNewSnowpack", "Data", "", "Snowpack", "model", "Model/Data Objects",
     NoTags},
    {"data.newControlRule", "actionNewControlRule", "Data", "", "AddControlRule", "data",
     "Model/Data Objects", NoTags},
    {"data.newTransect", "actionNewTransect", "Data", "", "AddTransect", "data",
     "Model/Data Objects", NoTags},
    {"data.newUnitHydrograph", "actionNewUnitHydrograph", "Data", "", "UnitHydrograph", "model",
     "Model/Data Objects", NoTags},
    {"data.newStreet", "actionNewStreet", "Data", "", "Street", "data", "Model/Data Objects",
     NoTags},
    {"data.newInlet", "actionNewInlet", "Data", "", "Inlet", "data", "Model/Data Objects", NoTags},

    // ── Layer / data import ─────────────────────────────────────────────
    {"import.swmmOutput", "actionAddSWMMOutput", "Import", "", "AddSWMMOutput", "home",
     "File/Import", NoTags},
    {"import.vector", "actionAddVectorData", "Import", "", "AddVector", "home", "File/Import",
     NoTags},
    {"import.raster", "actionAddRasterData", "Import", "", "AddRaster", "home", "File/Import",
     NoTags},
    {"import.wms", "actionAddWMSData", "Import", "", "AddWMS", "home", "File/Import", NoTags},
    {"import.wfs", "actionAddWFSData", "Import", "", "AddWFS", "home", "File/Import", NoTags},
    {"import.delimited", "actionAddDelimeteredData", "Import", "", "AddDelimetered", "home",
     "File/Import", NoTags},
    {"import.basemap", "actionAddBasemap", "Import", "", "AddBasemap", "home", "File/Import",
     NoTags},
    {"import.mesh2d", "actionAddMesh2D", "Import", "", "AddMesh", "home", "File/Import", NoTags},

    // ── Simulation ──────────────────────────────────────────────────────
    {"sim.run", "actionExecute", "Simulation", "Ctrl+R", "Execute", "home", "Analysis", NoTags},
    {"sim.check", "actionCheckModel", "Simulation", "", "ModelCheck", "", "Analysis",
     RequiresProject},
    {"sim.inspectHotstart", "actionInspectHotstart", "Simulation", "", "", "", "Analysis", NoTags},
    {"sim.componentExecution", "actionComponentExecution", "Simulation", "", "ComponentExecution",
     "", "Analysis", RequiresProject},
    {"sim.openInComposer", "actionOpenInComposer", "Simulation", "", "", "", "Analysis",
     RequiresProject},
    {"sim.pause", "actionPauseExecution", "Simulation", "", "PauseExecution", "home", "Analysis",
     NoTags},
    {"sim.stop", "actionCancelExecution", "Simulation", "Ctrl+.", "CancelExecution", "home",
     "Analysis", NoTags},

    // ── Results playback ────────────────────────────────────────────────
    // Pause has no face of its own: the strip's Play button shows it while playing.
    {"results.play", "actionPlay", "Playback", "", "Play", "playback", "Results", NoTags},
    {"results.pause", "actionPause", "Playback", "", "Pause", "", "Results", NoTags},
    {"results.stop", "actionStop", "Playback", "", "Stop", "playback", "Results", NoTags},
    {"results.skipBack", "actionSkipBack", "Playback", "", "SkipBack", "playback", "Results",
     NoTags},
    {"results.skipForward", "actionSkipForward", "Playback", "", "SkipForward", "playback",
     "Results", NoTags},
    {"results.setStyle", "actionSetStyle", "Playback", "", "Style", "playback", "Results", NoTags},
    {"view.showLegend", "actionShowLegend", "View", "", "Legend", "playback", "View", NoTags},

    // ── Analysis / reporting ────────────────────────────────────────────
    {"analysis.summarize", "actionSummarizeResults", "Analysis", "", "Summarize", "analysis",
     "Analysis", NoTags},
    {"analysis.report", "actionReport", "Analysis", "", "Report", "analysis", "Analysis", NoTags},
    {"analysis.tabularView", "actionTabularView", "Analysis", "Ctrl+Shift+A", "TableView",
     "analysis", "Analysis", NoTags},
    {"analysis.tabularResults", "actionTabularResults", "Analysis", "", "TabularResults",
     "analysis", "Analysis", NoTags},
    {"analysis.plotTimeSeries", "actionPlotTimeSeries", "Analysis", "Ctrl+T", "Chart", "analysis",
     "Analysis", NoTags},
    {"analysis.plotProfile", "actionPlotProfile", "Analysis", "Ctrl+Shift+T", "Profile", "analysis",
     "Analysis", NoTags},
    {"analysis.plotProfile2D", "actionPlotProfile2D", "Analysis", "", "Profile2D", "analysis",
     "Analysis", NoTags},
    {"analysis.savedProfiles", "actionSavedProfiles", "Analysis", "", "SavedProfiles", "analysis",
     "Analysis", NoTags},
    {"analysis.savedSections2D", "actionSaved2DSections", "Analysis", "", "Saved2DSections",
     "analysis", "Analysis", NoTags},
    {"analysis.flowBalanceDown", "actionFlowBalanceDownstream", "Analysis", "",
     "FlowBalanceDownstream", "analysis", "Analysis", NoTags},
    {"analysis.flowBalanceUp", "actionFlowBalanceUpstream", "Analysis", "", "FlowBalanceUpstream",
     "analysis", "Analysis", NoTags},
    {"analysis.travelTimeDown", "actionTravelTimeDownstream", "Analysis", "",
     "TravelTimeDownstream", "analysis", "Analysis", NoTags},
    {"analysis.travelTimeUp", "actionTravelTimeUpstream", "Analysis", "", "TravelTimeUpstream",
     "analysis", "Analysis", NoTags},
    {"analysis.particleTracer", "actionParticleTracer", "Analysis", "", "ParticleTracer",
     "analysis", "Analysis", NoTags},
    // Menu-only: it opens the same report viewer as Report, so a second
    // ribbon face would be a duplicate (process-aware editing plan §3.2).
    {"analysis.massBalance", "actionShowMassBalance", "Analysis", "", "Chartpie", "", "Analysis",
     NoTags},
    {"analysis.rainfallVisualization", "actionRainfallVisualization", "Analysis", "",
     "RainfallVisualization", "analysis", "Analysis", NoTags},
    {"analysis.export2DResults", "actionExport2DResults", "Analysis", "", "Export2DResults",
     "analysis", "Analysis", NoTags},

    // ── Mesh 2D / terrain ───────────────────────────────────────────────
    {"mesh.selectVertices", "actionMeshSelectVertex", "Mesh 2D", "", "SelectTriNode", "mesh2d",
     "Model/Mesh", Contextual2D},
    {"mesh.selectEdges", "actionMeshSelectEdge", "Mesh 2D", "", "SelectTriEdge", "mesh2d",
     "Model/Mesh", Contextual2D},
    {"mesh.selectCells", "actionPick2DCells", "Mesh 2D", "", "SelectCell", "mesh2d", "Model/Mesh",
     Contextual2D},
    // Cell Data — assign per-cell parameters from a raster or a vector field.
    {"mesh.assignFromRaster", "actionMeshAssignFromRaster", "Mesh 2D", "", "MeshAssignRaster",
     "mesh2d", "Model/Mesh", Contextual2D},
    {"mesh.assignFromVector", "actionMeshAssignFromVector", "Mesh 2D", "", "MeshAssignVector",
     "mesh2d", "Model/Mesh", Contextual2D},
    // Groundwater (2D) — preview of the pending [2D_AQUIFER] editor.
    {"mesh.gw2dParams", "actionMesh2DGWParams", "Mesh 2D", "", "GW2DParams", "mesh2d", "Model/Mesh",
     Contextual2D},
    {"mesh.gw2dSettings", "actionMesh2DGWSettings", "Mesh 2D", "", "GW2DSettings", "mesh2d",
     "Model/Mesh", Contextual2D},
    {"mesh.assignGroundwater", "actionAssignGroundwater", "Mesh 2D", "", "AssignGroundwater",
     "mesh2d", "Model/Mesh", Contextual2D},
    {"mesh.gw2dInitCond", "actionMesh2DGWInitCond", "Mesh 2D", "", "GW2DInit", "mesh2d",
     "Model/Mesh", Contextual2D},
    {"mesh.surfaceQuality2d", "actionMesh2DSurfaceQuality", "Mesh 2D", "", "SurfaceQuality",
     "mesh2d", "Model/Mesh", Contextual2D},
    {"mesh.assignSurfaceQuality", "actionAssignSurfaceQuality", "Mesh 2D", "",
     "AssignSurfaceQuality", "mesh2d", "Model/Mesh", Contextual2D},
    // Mesh 2D tab commands (process-aware editing plan, Phase 2).
    {"mesh.autoCouple", "actionMeshAutoCouple", "Mesh 2D", "", "Snap", "mesh2d", "Model/Mesh",
     Contextual2D},
    {"mesh.remap", "actionMeshRemap", "Mesh 2D", "", "Remap1D2D", "mesh2d", "Model/Mesh",
     Contextual2D},
    {"mesh.clearSelection", "actionMeshClearSelection", "Mesh 2D", "", "SelectNone", "mesh2d",
     "Model/Mesh", Contextual2D},
    {"mesh.editInTable", "actionMeshEditInTable", "Mesh 2D", "", "EditInTable", "mesh2d",
     "Model/Mesh", Contextual2D},
    {"mesh.assignInfiltration", "actionMeshAssignInfilToSelection", "Mesh 2D", "", "Inundation2D",
     "mesh2d", "Model/Mesh", Contextual2D},
    {"mesh.reviewOwnership", "actionMeshReviewOwnership", "Mesh 2D", "", "Warning", "mesh2d",
     "Model/Mesh", Contextual2D},
    // Two kinds of the panel's features: in the menu and the search, not on the ribbon.
    {"mesh.gw2dEdgeBoundaries", "actionMesh2DGWEdgeBoundaries", "Mesh 2D", "", "GWEdgeBoundaries",
     "", "Model/Mesh", Contextual2D},
    {"mesh.gw2dNodeBeds", "actionMesh2DGWNodeBeds", "Mesh 2D", "", "GWNodeBeds", "", "Model/Mesh",
     Contextual2D},
    {"mesh.snow", "actionMeshSnow", "Mesh 2D", "", "MeshSnow", "mesh2d", "Model", Contextual2D},
    {"mesh.heatFromRaster", "actionMeshHeatFromRaster", "Mesh 2D", "", "MeshHeatRaster", "mesh2d",
     "Model/Mesh", Contextual2D},
    {"mesh.profile", "actionMeshProfile", "Mesh 2D", "", "MeshProfile", "mesh2d", "Model/Mesh",
     Contextual2D},
    // Menu and palette mirror of the Mesh 2D process picker (no ribbon face).
    {"mesh.process.surfaceFlow", "actionMeshProcessSurfaceFlow", "Mesh 2D", "", "", "",
     "Model/Mesh/Process", Contextual2D},
    {"mesh.process.infiltration", "actionMeshProcessInfiltration", "Mesh 2D", "", "", "",
     "Model/Mesh/Process", Contextual2D},
    {"mesh.process.groundwater", "actionMeshProcessGroundwater", "Mesh 2D", "", "", "",
     "Model/Mesh/Process", Contextual2D},
    {"mesh.process.surfaceQuality", "actionMeshProcessSurfaceQuality", "Mesh 2D", "", "", "",
     "Model/Mesh/Process", Contextual2D},
    {"mesh.process.snow", "actionMeshProcessSnow", "Mesh 2D", "", "", "", "Model/Mesh/Process",
     Contextual2D},
    {"mesh.process.heat", "actionMeshProcessHeat", "Mesh 2D", "", "", "", "Model/Mesh/Process",
     Contextual2D},
    {"terrain.profile", "actionTerrainProfile", "Model", "", "TerrainProfile", "terrain", "Model",
     NoTags},
    {"terrain.saveOnline", "actionSaveOnlineTerrain", "Model", "", "SaveOnlineTerrain", "terrain",
     "Model", NoTags},

    // ── View / panels (dock toggle actions; objectNames assigned where
    //    the View → Panels menu is built) ────────────────────────────────
    {"view.styleManager", "actionStyleManager", "View", "", "StyleManager", "view", "Tools",
     NoTags},
    {"view.layerStylingDock", "actionLayerStylingDock", "Panels", "Ctrl+8", "LayerStyling", "view",
     "View", NoTags},
    {"view.dock.timeSeries", "actionToggleDockTimeSeries", "Panels", "", "DockTimeSeries", "",
     "View/Panels", NoTags},
    {"view.dock.profiles1D", "actionToggleDockProfiles1D", "Panels", "", "DockProfiles1D", "",
     "View/Panels", NoTags},
    {"view.dock.profiles2D", "actionToggleDockProfiles2D", "Panels", "", "DockProfiles2D", "",
     "View/Panels", NoTags},
    {"view.dock.terrainProfiles", "actionToggleDockTerrainProfiles", "Panels", "",
     "DockTerrainProfiles", "", "View/Panels", NoTags},
    // ── Scenario Manager (HydroCouple/openswmm.gui#20) ───────────────────
    // A GeoPackage project's scenarios, revisions, compares and patches. The tab of
    // design screens 01 and 22; each command is enabled while the active project has history.
    {"history.workspace", "actionScenarioManager", "Scenario Manager", "", "ScenarioManager",
     "history", "Scenario Manager", NoTags},
    {"history.newScenario", "actionNewScenario", "Scenario Manager", "", "ScenarioNew", "history",
     "Scenario Manager", NoTags},
    {"history.switchScenario", "actionSwitchScenario", "Scenario Manager", "", "ScenarioSwitch",
     "history", "Scenario Manager", NoTags},
    {"history.milestone", "actionMilestone", "Scenario Manager", "", "Milestone", "history",
     "Scenario Manager", NoTags},
    {"history.updateFromBaseline", "actionUpdateFromBaseline", "Scenario Manager", "",
     "UpdateFromBaseline", "history", "Scenario Manager", NoTags},
    {"history.followBaseline", "actionFollowBaseline", "Scenario Manager", "", "FollowBaseline",
     "history", "Scenario Manager", NoTags},
    {"history.commit", "actionCommitRevision", "Scenario Manager", "", "Commit", "history",
     "Scenario Manager", NoTags},
    {"history.undoRevision", "actionUndoRevision", "Scenario Manager", "", "UndoRevision",
     "history", "Scenario Manager", NoTags},
    {"history.compareWith", "actionCompareWith", "Scenario Manager", "", "CompareWith", "history",
     "Scenario Manager", NoTags},
    {"history.combineInto", "actionCombineInto", "Scenario Manager", "", "CombineInto", "history",
     "Scenario Manager", NoTags},
    {"history.exportPatch", "actionExportPatch", "Scenario Manager", "", "ExportPatch", "history",
     "Scenario Manager", NoTags},
    {"history.applyPatch", "actionApplyPatch", "Scenario Manager", "", "ApplyPatch", "history",
     "Scenario Manager", NoTags},
    {"history.resultDeltas", "actionResultDeltas", "Scenario Manager", "", "ResultDeltas",
     "history", "Scenario Manager", NoTags},
    {"history.plotVsBaseline", "actionPlotVsBaseline", "Scenario Manager", "", "PlotVsBaseline",
     "history", "Scenario Manager", NoTags},
    {"history.controlActions", "actionControlActions", "Scenario Manager", "", "ControlActions",
     "history", "Scenario Manager", NoTags},
    {"history.cleanUp", "actionCleanUpHistory", "Scenario Manager", "", "CleanUpHistory", "history",
     "Scenario Manager", NoTags},
    {"view.dock.toolbox", "actionToggleDockToolbox", "Panels", "", "DockToolbox", "analysis",
     "View/Panels", NoTags},
    {"view.dock.layers", "actionToggleDockLayers", "Panels", "", "DockLayers", "", "View/Panels",
     NoTags},
    {"view.dock.objectBrowser", "actionToggleDockObjectBrowser", "Panels", "", "DockObjectBrowser",
     "", "View/Panels", NoTags},
    {"view.dock.properties", "actionToggleDockProperties", "Panels", "", "DockProperties", "",
     "View/Panels", NoTags},
    {"view.dock.sectionView", "actionToggleDockSectionView", "Panels", "", "DockSectionView", "",
     "View/Panels", NoTags},
    {"view.dock.groundwater", "actionToggleDockGroundwater", "Panels", "", "GroundwaterTable", "",
     "View/Panels", NoTags},
    {"view.dock.attributeTable", "actionToggleDockAttributeTable", "Panels", "",
     "DockAttributeTable", "", "View/Panels", NoTags},
    {"view.dock.legend", "actionToggleDockLegend", "Panels", "", "DockLegend", "", "View/Panels",
     NoTags},
    {"view.dock.particleTracer", "actionToggleDockParticleTracer", "Panels", "",
     "DockParticleTracer", "", "View/Panels", NoTags},
    {"view.dock.scenarios", "actionToggleDockScenarios", "Panels", "", "DockScenarios", "",
     "View/Panels", NoTags},
    {"view.dock.changes", "actionToggleDockChanges", "Panels", "", "DockChanges", "", "View/Panels",
     NoTags},
    {"view.dock.controlActions", "actionToggleDockControlActions", "Panels", "",
     "DockControlActions", "", "View/Panels", NoTags},
    {"view.dock.changeDetails", "actionToggleDockChangeDetails", "Panels", "", "DockChangeDetails",
     "", "View/Panels", NoTags},
    {"view.dock.simulationStatus", "actionToggleDockSimulationStatus", "Panels", "",
     "DockSimulationStatus", "home", "View/Panels", NoTags},
    {"view.dock.messageLogs", "actionToggleDockMessageLogs", "Panels", "", "DockMessageLogs", "",
     "View/Panels", NoTags},
    {"view.dock.features", "actionToggleDockFeatures", "Panels", "", "DockFeatures", "",
     "View/Panels", NoTags},
    // A-13: "Go to" commands carry the panel shortcuts. They open a closed panel and move
    // the keyboard focus into it; the toggles above hide one. Ctrl+digit (Cmd+digit on macOS),
    // never Ctrl+Alt: Windows reports AltGr as Ctrl+Alt, so Ctrl+Alt+digit ate AltGr characters.
    {"view.focus.toolbox", "actionFocusDockToolbox", "Panels", "", "DockToolbox", "",
     "View/Panels/Go to Panel", NoTags},
    {"view.focus.layers", "actionFocusDockLayers", "Panels", "Ctrl+1", "DockLayers", "",
     "View/Panels/Go to Panel", NoTags},
    {"view.focus.objectBrowser", "actionFocusDockObjectBrowser", "Panels", "Ctrl+2",
     "DockObjectBrowser", "", "View/Panels/Go to Panel", NoTags},
    {"view.focus.properties", "actionFocusDockProperties", "Panels", "Ctrl+3", "DockProperties", "",
     "View/Panels/Go to Panel", NoTags},
    {"view.focus.attributeTable", "actionFocusDockAttributeTable", "Panels", "Ctrl+4",
     "DockAttributeTable", "", "View/Panels/Go to Panel", NoTags},
    {"view.focus.legend", "actionFocusDockLegend", "Panels", "Ctrl+5", "DockLegend", "",
     "View/Panels/Go to Panel", NoTags},
    {"view.focus.simulationStatus", "actionFocusDockSimulationStatus", "Panels", "Ctrl+6",
     "DockSimulationStatus", "", "View/Panels/Go to Panel", NoTags},
    {"view.focus.messageLogs", "actionFocusDockMessageLogs", "Panels", "Ctrl+7", "DockMessageLogs",
     "", "View/Panels/Go to Panel", NoTags},
    {"view.focus.sectionView", "actionFocusDockSectionView", "Panels", "Ctrl+9", "DockSectionView",
     "", "View/Panels/Go to Panel", NoTags},
    {"view.focus.groundwater", "actionFocusDockGroundwater", "Panels", "", "GroundwaterTable", "",
     "View/Panels/Go to Panel", NoTags},
    {"view.focus.features", "actionFocusDockFeatures", "Panels", "Ctrl+0", "DockFeatures", "",
     "View/Panels/Go to Panel", NoTags},
    {"view.focus.particleTracer", "actionFocusDockParticleTracer", "Panels", "",
     "DockParticleTracer", "", "View/Panels/Go to Panel", NoTags},
    {"view.focus.scenarios", "actionFocusDockScenarios", "Panels", "", "DockScenarios", "",
     "View/Panels/Go to Panel", NoTags},
    {"view.focus.changes", "actionFocusDockChanges", "Panels", "", "DockChanges", "",
     "View/Panels/Go to Panel", NoTags},
    {"view.focus.controlActions", "actionFocusDockControlActions", "Panels", "",
     "DockControlActions", "", "View/Panels/Go to Panel", NoTags},
    {"view.focus.changeDetails", "actionFocusDockChangeDetails", "Panels", "", "DockChangeDetails",
     "", "View/Panels/Go to Panel", NoTags},
    {"view.focus.timeSeries", "actionFocusDockTimeSeries", "Panels", "", "DockTimeSeries", "",
     "View/Panels/Go to Panel", NoTags},
    {"view.focus.profiles1D", "actionFocusDockProfiles1D", "Panels", "", "DockProfiles1D", "",
     "View/Panels/Go to Panel", NoTags},
    {"view.focus.profiles2D", "actionFocusDockProfiles2D", "Panels", "", "DockProfiles2D", "",
     "View/Panels/Go to Panel", NoTags},
    {"view.focus.terrainProfiles", "actionFocusDockTerrainProfiles", "Panels", "",
     "DockTerrainProfiles", "", "View/Panels/Go to Panel", NoTags},
    {"view.showWelcome", "actionShowWelcome", "View", "", "Welcome", "view", "Help", NoTags},

    // ── Tools / window / help ───────────────────────────────────────────
    {"tools.plugins", "actionPlugins", "Tools", "", "Plugins", "", "Tools", NoTags},
    {"window.minimize", "actionWindowMinimize", "Window", "Ctrl+M", "WindowMinimize", "", "Window",
     NoTags},
    {"window.zoom", "actionWindowZoom", "Window", "", "WindowZoom", "", "Window", NoTags},
    {"app.commandPalette", "actionCommandPalette", "Application", "Ctrl+Shift+P", "CommandPalette",
     "strip", "View", NoTags},
    {"view.mapTools", "actionShowMapTools", "View", "", "", "", "View", NoTags},
    {"view.focusMapTools", "actionFocusMapTools", "View", "F6", "", "", "View", NoTags},
    {"view.playbackControls", "actionShowPlaybackControls", "View", "", "", "", "View", NoTags},
    // 3D globe viewer (design spec section 9): the View tab's 3D View faces (owner 2026-12-09).
    // The single-key shortcuts act while the map has the keyboard focus (scene/sceneviewactions.h).
    {"view.viewControls", "actionShowViewControls", "View", "", "ViewControls", "view", "View",
     NoTags},
    {"view3d.perspective", "actionView3DPerspective", "View", "", "Perspective", "view",
     "View/3D View", NoTags},
    {"view3d.ortho", "actionView3DOrtho", "View", "", "Orthographic", "view", "View/3D View",
     NoTags},
    {"view3d.plan", "actionView3DPlan", "View", "", "PlanView", "view", "View/3D View", NoTags},
    {"view3d.lockPlan", "actionView3DLockPlan", "View", "P", "Lock", "view", "View/3D View",
     NoTags},
    {"view3d.northUp", "actionView3DNorthUp", "View", "N", "CompassNorth", "view", "View/3D View",
     NoTags},
    // Menu and palette only: the two faces above cover it.
    {"view3d.toggleProjection", "actionView3DToggleProjection", "View", "O", "", "", "View/3D View",
     NoTags},
    // The sun is the application's (every 3D view): the menu, and the View tab's Lighting face.
    {"view3d.lighting", "actionView3DLighting", "View", "", "Lighting", "view", "View/3D View",
     NoTags},
    {"view.mapRenderer2D", "actionMapRenderer2D", "View", "", "Canvas2D", "view",
     "View/Map Renderer", NoTags},
    {"view.mapRenderer3D", "actionMapRenderer3D", "View", "", "Scene3D", "view",
     "View/Map Renderer", NoTags},
    {"help.keyboardShortcuts", "actionKeyboardShortcuts", "Help", "", "KeyboardShortcuts", "",
     "Help", NoTags},
    {"app.help", "actionHelp", "Help", "std:HelpContents", "Help", "", "Help", NoTags},
    {"app.about", "actionAbout", "Help", "", "About", "", "Help", NoTags},
};

inline constexpr std::size_t kActionCatalogSize = std::size(kActionCatalog);

/// Known compact-toolbar tab ids ("" = menu-only entry). The View tab, dissolved into
/// Home → Window by the process-aware editing plan (§4), returned on 2026-12-09 (owner) for the
/// renderer, 3D display, 3D camera, sun and window faces: 1D and 2D results render in 3D with or
/// without a terrain, so those controls could not stay on the contextual Terrain tab.
inline constexpr const char *kActionCatalogTabs[] = {
    "home", "view", "model", "data", "terrain", "mesh2d", "analysis", "history", "features",
};

/// Stable pseudo-tab ID of the right end of the tab strip, visible on every tab.
inline constexpr const char *kActionCatalogStrip = "strip";

/// Stable pseudo-tab ID of the core of the floating Map tools bar, shown on every map.
inline constexpr const char *kActionCatalogMapTools = "maptools";

/// Stable pseudo-tab ID of the playback strip above the status bar (replaced the Animation tab).
inline constexpr const char *kActionCatalogPlayback = "playback";

} // namespace openswmmvis::ui

#endif // ACTIONCATALOG_H
