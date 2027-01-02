#
# CMakeLists.txt — SWMMVis
#
# SPDX-License-Identifier: GPL-3.0-or-later
#

cmake_minimum_required(VERSION 3.21)

include(GNUInstallDirs)

project(
    SWMMVis
    VERSION 6.0.0
    LANGUAGES C CXX
    HOMEPAGE_URL "https://github.com/hydrocouple/openswmm.gui"
    DESCRIPTION "A SWMM model setup, analysis, and visualization tool"
)

# Package the header-only extension API without the GIS/engine application dependencies.
option(SWMMVIS_SDK_ONLY "Configure only the public GUI extension SDK" OFF)
if(SWMMVIS_SDK_ONLY)
    find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network)
    # With an engine package, the SDK also carries its engine component (the engine's headers,
    # link stub and ABI tag), which plugins built with REQUIRES_ENGINE_ABI need.
    if(OPENSWMMENGINE_INSTALL_DIR)
        list(PREPEND CMAKE_PREFIX_PATH "${OPENSWMMENGINE_INSTALL_DIR}")
        find_package(OpenSWMMEngine CONFIG REQUIRED)
    endif()
    include(cmake/GuiExtensionSdk.cmake)
    return()
endif()

# An unspecified single-configuration build otherwise disables optimization,
# making interactive water reconstruction and flow playback visibly stall.
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build configuration" FORCE)
endif()

# ---------------------------------------------------------------------------
# Compile cache. The gui test targets each compile their own copies of the
# app sources they list (330+ targets; single TUs recompiled up to ~27x per
# full build), so a content-addressed compile cache collapses the duplicate
# work into cache hits — including across the revert/reapply cycles the
# validation workflow leans on. Opt out with -DSWMMVIS_USE_CCACHE=OFF, or
# by pre-setting CMAKE_<LANG>_COMPILER_LAUNCHER yourself.
# ---------------------------------------------------------------------------
option(SWMMVIS_USE_CCACHE "Route compiles through ccache when available" ON)
if(SWMMVIS_USE_CCACHE AND NOT CMAKE_CXX_COMPILER_LAUNCHER)
    find_program(SWMMVIS_CCACHE_EXECUTABLE ccache)
    if(SWMMVIS_CCACHE_EXECUTABLE)
        set(CMAKE_C_COMPILER_LAUNCHER   "${SWMMVIS_CCACHE_EXECUTABLE}")
        set(CMAKE_CXX_COMPILER_LAUNCHER "${SWMMVIS_CCACHE_EXECUTABLE}")
        message(STATUS "ccache enabled: ${SWMMVIS_CCACHE_EXECUTABLE}")
    endif()
endif()

set(PROJECT_VERSION_SUFFIX "-alpha.4")

configure_file(
    ${PROJECT_SOURCE_DIR}/include/version.h.in
    ${PROJECT_SOURCE_DIR}/include/version.h
)

if(WIN32)
    configure_file(
        ${PROJECT_SOURCE_DIR}/resources/swmmvis.rc.in
        ${PROJECT_SOURCE_DIR}/resources/swmmvis.rc
        @ONLY
    )
endif()

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC_SEARCH_PATHS forms)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Source files are UTF-8. Without /utf-8 MSVC reads them as the system ANSI
# codepage and bakes UTF-8 string literals (×, ², ³, °, …) into the binary as
# mojibake. GCC/Clang already default to UTF-8 for both input and execution
# charset, so the flag is MSVC-only.
if(MSVC)
    add_compile_options(/utf-8)
endif()

# GCC 15.1 and 15.2 merge a*b±c pairs into fused multiply-adds that read the
# wrong operands (fixed in 15.3): ProfilePlotWidget::zoomBy drew an empty
# profile on Ubuntu 26.04, whose amd64v3 GCC may use FMA by default. No fused
# multiply-adds, as in the engine's builds.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    add_compile_options(-ffp-contract=off)
endif()

# M_PI and friends are not standard C++; MSVC's <cmath> defines them only when
# _USE_MATH_DEFINES is set before the header is first pulled in. 16 sources and
# headers under src/mesh, src/ui, src/plot, src/layers, src/render and src/map
# use M_PI, and include/mesh/meshquadquality.h is one of them — so the per-file
# `#define _USE_MATH_DEFINES` idiom would have to be repeated in every one AND
# stay ahead of every transitive <cmath> (Qt headers pull it in freely), which
# is a rule that quietly breaks the next time someone reorders an include.
# Defined once for the whole directory instead, like /utf-8 above: it only adds
# the M_* constants, and it reaches the gui test targets too, which include the
# same mesh headers. GCC/Clang expose M_PI by default, so this is MSVC-only.
if(MSVC)
    add_compile_definitions(_USE_MATH_DEFINES)
endif()

option(SWMMVIS_BUILD_TESTS "Build unit tests" ON)

# Project CMake helpers live under cmake/.
list(PREPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")
include(BuildInfo)

# ── Qt root discovery from env ──────────────────────────────────────────────
# CMakePresets inject CMAKE_PREFIX_PATH from $env{QT_ROOT_DIR}. Replicate the
# same behavior for non-preset `cmake -B build` invocations so a developer
# with QT_ROOT_DIR (or Qt6_DIR / QTDIR) exported in their shell can configure
# without a preset. list(PREPEND) keeps cache-var / command-line overrides
# winning when both mechanisms are active.
foreach(_qt_env_var IN ITEMS QT_ROOT_DIR Qt6_DIR QTDIR)
    if(DEFINED ENV{${_qt_env_var}} AND NOT "$ENV{${_qt_env_var}}" STREQUAL "")
        list(PREPEND CMAKE_PREFIX_PATH "$ENV{${_qt_env_var}}")
        message(STATUS "Qt: picking up $ENV{${_qt_env_var}} from env var ${_qt_env_var}")
        break()
    endif()
endforeach()
unset(_qt_env_var)

# ── Qt ──────────────────────────────────────────────────────────────────────
find_package(QT NAMES Qt6 Qt5 REQUIRED
    COMPONENTS Widgets OpenGL OpenGLWidgets Network Concurrent LinguistTools Svg
               Quick QuickWidgets Qml PrintSupport)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED
    COMPONENTS Widgets OpenGL OpenGLWidgets Network Concurrent LinguistTools Svg Charts
               Quick QuickWidgets Qml PrintSupport)
# QSG-2D-1M Phase 8 — qsb compilation for the scalar-fill material shaders.
if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    find_package(Qt6 REQUIRED COMPONENTS ShaderTools)
    # 3D globe viewer P2.3 — the globe renderer's QRhi (<rhi/qrhi.h>) comes with GuiPrivate.
    find_package(Qt6 REQUIRED COMPONENTS GuiPrivate)
endif()

# ── GDAL (GIS/CRS) ──────────────────────────────────────────────────────────
find_package(GDAL REQUIRED)

# ── OpenSSL (AES-256 encryption for stored credentials) ─────────────────────
find_package(OpenSSL REQUIRED)

# ── nanoflann (header-only KD-tree for spatial queries) ─────────────────────
find_package(nanoflann CONFIG REQUIRED)

# ── QPropertyModel (sibling checkout, else GitHub fetch) ────────────────────
include(FetchQPropertyModel)

# ── openswmm.engine (hard dependency — sibling checkout or GitHub fetch) ─────
include(FetchOpenSWMMEngine)
include(FetchHydroCoupleOgc)
include(GuiExtensionSdk)
include(FetchOpenSWMMData)
include(FetchSwmmvisAutomation)
# MeshKit: the pinned release (cmake/FetchMeshKit.cmake); a sibling ../MeshKit
# checkout while developing it alongside.
include(FetchMeshKit)
install(FILES ${meshkit_SOURCE_DIR}/LICENSE ${meshkit_SOURCE_DIR}/NOTICE ${meshkit_SOURCE_DIR}/RELICENSING.md
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/MeshKit)
install(FILES ${meshkit_SOURCE_DIR}/vendor/predicates/LICENSE
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/MeshKit RENAME predicates.txt)

# ── Additional engine versions shipped as subprocess workers ────────────────
# EPA SWMM 5.2.4 (pinned tag on the build-v5.2.4 branch), compiled statically
# into openswmm-legacy-worker-5.2.4 and bundled beside the 5.3.0 worker.
include(EngineVersions)

# Compatibility name for existing test/consumer targets.
add_library(predicates_lib ALIAS meshkit_predicates)

set(TS_FILES translation/SWMMVis_en_US.ts)

# macOS / Windows icons
set(MACOSX_BUNDLE_ICON_FILE swmmvis.icns)
set(app_icon_macos "${CMAKE_CURRENT_SOURCE_DIR}/resources/swmmvis.icns")
set_source_files_properties(${app_icon_macos} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
set(app_icon_resource_windows "${CMAKE_CURRENT_SOURCE_DIR}/resources/swmmvis.rc")

set(
    PROJECT_SOURCES

        # ── App ──────────────────────────────────────────────────────────────
        include/swmmvis.h
        src/swmmvisextensions.cpp
        include/plugins/extensionsharedribbon.h
        src/plugins/extensionsharedribbon.cpp
        src/swmmvistimeseries.cpp
        src/plugins/extensionmodelaccess.cpp
        include/plugins/extensiontimeseriesaccess.h
        src/plugins/extensiontimeseriesaccess.cpp
        include/plugins/extensionviewaccess.h
        src/plugins/extensionviewaccess.cpp
        src/plugins/extensionmodelevents.cpp
        src/plugins/extensionlayerevents.cpp
        src/plugins/extensionresultsevents.cpp
        include/plugins/extensionresultsreader.h
        src/plugins/extensionresultsreader.cpp
        include/swmmvisapplication.h
        include/swmmvisprojectwindow.h
        include/swmmvissplashscreen.h

        # ── Core ─────────────────────────────────────────────────────────────
        include/core/measurementunitmanager.h
        include/core/openswmmvislogmessage.h
        include/core/openswmmvisservice.h
        include/core/queryparser.h
        include/core/preferencesmanager.h
        include/core/linkrenderingprefs.h
        include/core/noderenderingprefs.h
        include/core/meshbcrenderingprefs.h
        include/core/selectionrenderingprefs.h
        include/core/unitsystem.h
        include/core/loadprogress.h
        include/core/crsreproject.h
        include/core/gageassignment.h
        include/core/gageblend.h
        include/core/gisdatapaths.h
        include/core/swmmdatetime.h
        include/core/swmmdatetimeformat.h
        include/selection/selectionmanager.h
        include/selection/gisselectionbridge.h
        include/selection/selectbylocation.h
        include/selection/selectionops.h
        # Scenario management: scenarios, revisions and changes of a GeoPackage project.
        include/history/scenariohistory.h
        include/history/revisiongraphmodel.h
        include/history/scenariolistmodel.h
        include/history/changesetmodel.h
        include/history/patchdigest.h
        include/history/exportseriesmodel.h
        include/history/patchseriesmodel.h
        include/history/scenarioservice.h
        include/history/lanecolors.h
        include/history/journalrecorder.h
        include/history/engineobjectdescriber.h
        include/history/patchapplymodel.h
        include/history/resultdeltamodel.h
        include/history/updateplanmodel.h
        include/history/cleanupmodel.h
        include/history/exportprojectmodel.h
        include/history/controlactionsmodel.h
        include/history/combineplanmodel.h
        include/history/savedview.h

        # ── Animation ────────────────────────────────────────────────────────
        include/animation/animationcontroller.h

        # ── Render ───────────────────────────────────────────────────────────
        include/render/categoricalpalette.h
        # Slice BB-α — color-ramp data type + interval binner.
        include/render/colorramp.h
        include/render/intervalbinner.h
        # Slice US.1 — shared classification scheme (UNIFIED_STYLING plan S1).
        include/render/classificationscheme.h
        include/render/classificationcolorsampler.h
        # P2 — static/dynamic source + range-mode spine (header-only enums).
        include/render/attributesource.h
        include/render/sizechannel.h
        include/render/labelconfig.h
        # Slice US.B3 — shared label painter (UNIFIED_STYLING plan B3).
        include/render/labelpainter.h
        include/render/basemaprenderparams.h
        include/render/stylefileio.h
        include/render/expressionevaluator.h
        # Slice BI Phase 8.13.7-α / 8.13.43-α — typed data-defined scalar.
        include/render/datadefined.h
        # Slice BI Phase 8.13.6.1 — IFeatureRenderer abstraction + types.
        include/render/featureref.h
        include/render/symbollayer.h
        include/render/symbolstyle.h
        include/render/legendsymbolitem.h
        include/render/ifeaturerenderer.h
        # Slice BB Phase 8.6.16 — shared model for on-canvas legend chrome.
        include/render/legendoverlaystyle.h
        # Model for the map's animation date/time box.
        include/render/timeoverlaystyle.h
        # Box settings shared by the legend and the date/time box, and their drawing.
        include/render/mapboxstyle.h
        include/render/mapboxchrome.h
        # Map legend lines, layout and drawing.
        include/render/legendentry.h
        include/render/legenditemtree.h
        include/render/legendlayout.h
        include/render/legendpainter.h
        # Number format of a layer's class labels (shared by its renderers and the legend).
        include/render/numberlabelformat.h
        # Slice BI Phase 8.13.6.2 — concrete renderer classes.
        # SingleSymbol + Graduated are functional v1; Categorized + RuleBased
        # are stubs (JSON + paint) — UI editors land in Slice BI.3.
        include/render/renderers/singlesymbolrenderer.h
        include/render/renderers/graduatedrenderer.h
        include/render/renderers/categorizedrenderer.h
        include/render/renderers/rulebasedrenderer.h
        # Slice Z.9 — continuous-color (no-bins) renderer
        # (RENDERING_RULE_MODEL_PLAN.md §5).
        include/render/renderers/unclassedcolorsrenderer.h
        # Slice BI Phase 8.13.6.7 — raster-renderer sister interface +
        # SingleBandPseudoColor stub.
        include/render/irasterrenderer.h
        include/render/renderers/singlebandpseudocolorrenderer.h
        # VS.6 — categorical / paletted raster renderer.
        include/render/renderers/palettedrasterrenderer.h
        # Raster symbology — ClassificationScheme-driven graduated renderer,
        # explicit RGB composite renderer, and the id→class factory used by
        # StyleFileIO / ProjectSerializer.
        include/render/renderers/graduatedrasterrenderer.h
        include/render/renderers/multibandcolorrenderer.h
        include/render/rasterrendererfactory.h
        # Slice S1 (RENDERING_OUTPUT_SUBLAYERS_PLAN.md) — sublayer foundation:
        # ISublayer interface, SublayerStyle property-bag base, SizeUnit enum,
        # and the screen-pixel inverse-zoom helpers consumed by S2+ sublayers.
        include/render/sizeunit.h
        include/render/screenpixels.h
        include/render/sublayerstyle.h
        include/render/isublayer.h
        # Slice S2.1 — host mixin a layer adopts to expose a sublayer list +
        # the AnimationController dispatch contract (only dynamic sublayers
        # invalidate per tick — RENDERING_OUTPUT_SUBLAYERS_PLAN.md §2 Decision 3).
        include/render/isublayerhost.h
        # Slice U-0 — granular per-Category sublayer base + archetype style
        # bags (Point / Line / Polygon). Replaces the legacy NodeMarker /
        # ConduitLine / ConduitArrow / SubcatchmentFill mix with one
        # FeatureSublayer instance per SWMMModelLayer::Category (11 total).
        include/render/sublayers/feature/featuresublayerstyle.h
        include/render/sublayers/feature/featuresublayer.h
        # Slice S5 — five 2D sublayer classes for the SWMM2DResultsLayer mix.
        include/render/meshattributes.h
        include/render/sublayers/attributecoloredstyle.h
        include/render/sublayers/meshfillsublayer.h
        include/render/sublayers/meshedgesublayer.h
        include/render/sublayers/meshnodesublayer.h
        include/render/sublayers/velocityvectorsublayer.h
        include/render/sublayers/flowstreaksublayer.h
        include/render/flowparticleribbons.h
        include/render/flowparticles.h
        include/render/flowparticlefields.h
        include/render/flowparticlecontroller.h
        include/render/flowparticlemesh.h
        include/render/flowparticlelayercontroller.h
        include/render/sublayers/isolinesublayer.h
        include/render/sublayers/contourbandsublayer.h
        include/render/sublayers/resultscalarsublayer.h
        include/render/sublayers/resultvectorsublayer.h
        include/io/mesh2dresultvector.h
        include/io/mesh2dscalarframe.h
        include/io/mesh2dresultvariable.h
        include/io/mesh2dlivevariables.h
        include/io/mesh2dderivedvariables.h
        include/io/mesh2dvariablegisexport.h
        include/ui/dialogs/resultvariableexportdialog.h
        include/render/resultscalargeometry.h
        include/render/sublayers/scalarfillsublayer.h
        # Mesh styling restructure — BC indicators + coupled-node markers as
        # first-class sublayers.
        include/render/sublayers/meshbcsublayer.h
        include/render/sublayers/couplednodesublayer.h
        include/render/sublayers/coupledcellsublayer.h
        include/render/sublayers/watersurfacesublayer.h
        include/render/sublayers/groundwatertablesublayer.h
        include/render/sublayers/surchargesublayer.h
        include/render/sublayers/pipefullnesssublayer.h
        include/render/sublayers/groundwatermarkersublayer.h
        include/layers/groundwatermapmarkers.h
        include/layers/roofdelivery.h
        # Slice Z.1 — layer-scope Rule + RuleList (Q_OBJECT classes;
        # AUTOMOC needs the headers in this list).
        include/render/rule.h
        include/render/rulelist.h
        # Slice B.6c — SymbolStyleAdapter (Q_OBJECT — AUTOMOC needs it).
        include/render/symbolstyleadapter.h
        # Slice DM.1 — IAttributeProvider seam (Q_DECLARE_INTERFACE +
        # Q_DECLARE_METATYPE). Header-only; listing keeps it in the
        # project tree for tooling and AUTOMOC interface discovery on
        # layers that Q_INTERFACES it.
        include/render/iattributeprovider.h
        # Slice Z.4 — canonical MarkerShape enum + typed
        # MarkerSymbolLayerSpec (RENDERING_RULE_MODEL_PLAN.md §6.1).
        include/render/markershape.h
        include/render/markersymbollayer.h
        # Slice Z.5 — typed LineSymbolLayerSpec + arrow spec
        # (RENDERING_RULE_MODEL_PLAN.md §6.2).
        include/render/linesymbollayer.h
        # Slice Z.5b — polyline perpendicular offset.
        include/render/polylineoffset.h
        # Slice Z.6 — Raster + TIN Symbol Layer specs
        # (RENDERING_RULE_MODEL_PLAN.md §6.4).
        include/render/rastersymbollayers.h
        # Slice Z.7 — animation bin sampler
        # (RENDERING_RULE_MODEL_PLAN.md §14.1).
        include/render/binsampler.h
        # Slice Z.11 — Symbol Levels paint-order helper
        # (RENDERING_RULE_MODEL_PLAN.md §8).
        include/render/symbollevels.h
        # Slice Z.17-files — native .swmm-rule.json I/O
        # (RENDERING_RULE_MODEL_PLAN.md §12.1).
        include/render/rulelistio.h
        # Slice Z.17b — QGIS .qml import/export for Rule Lists.
        include/render/qmlrulelistio.h
        # Slice Z.13-data — TemporalSpec for the Temporal tab.
        include/render/temporalspec.h
        # Slice Z.14-data — MaskSpec for the Mask tab.
        include/render/maskspec.h
        # Slice Z.14-paint — runtime clip-path resolver.
        include/render/maskclipresolver.h
        # Slice Z.15-data — AuxiliaryStorageSpec for the Auxiliary Storage tab.
        include/render/auxiliarystoragespec.h
        # Slice Z.16-data — JoinSpec for the Joins tab.
        include/render/joinspec.h
        # Slice Z.12-data — DiagramSpec for the Diagrams tab.
        include/render/diagramspec.h
        # QSG-2D-1M — pure rendering-decision helpers for the 2D mesh /
        # results QSG renderers (perf stats, dirty domains, LOD policy,
        # chunked render culling, static geometry buffers, async guard).
        include/render/qsg2drenderstats.h
        include/render/qsg2ddirtystate.h
        include/render/qsg2dlodpolicy.h
        include/render/meshrenderchunkindex.h
        include/render/meshstaticgeometrybuffers.h
        include/render/qsg2dasyncresult.h
        # QSG-2D-1M Phase 7/8 — async contour worker + GPU ramp LUT math.
        include/render/contourjob.h
        include/render/resultscalargeometry.h
        include/render/scalarramplut.h
        include/map/scalarfillmaterial.h
        include/map/scalarbandmaterial.h
        include/map/flowparticlenode.h

        # ── Plot ─────────────────────────────────────────────────────────────
        include/plot/profilerouter.h
        include/plot/profilebuilder.h
        include/plot/profilenetworkadapter.h
        include/plot/profileplotwidget.h
        include/plot/profileattributesampler.h
        include/plot/profileattributetrackoptions.h
        include/plot/profileattributetrackswidget.h
        include/plot/profileplotoptions.h
        include/assignment/groundwatertransportassignment.h
        include/ui/dialogs/surfaceownershipdialog.h
        include/assignment/surfaceownership.h
        include/ui/dialogs/groundwaterassigndialog.h
        include/project/groundwaterrecipestore.h
        include/assignment/groundwaterassignment.h
        include/assignment/groundwaterreactionlaws.h
        include/assignment/groundwaterzones.h
        include/assignment/raingageassignment.h
        include/assignment/meshassignmentsampling.h
        include/assignment/rasterfluxintegration.h
        include/assignment/spatialassignment.h
        include/project/profilesectionstore.h
        include/project/savedprofiles.h
        include/plot/propertyjson.h
        include/project/savedprofilebinding.h
        include/plot/profilezoom.h
        include/project/savedprofilesmodel.h
        include/ui/dialogs/savedprofilesdialog.h
        include/plot/profileelementmodel.h
        include/plot/profiledisplayrows.h
        include/ui/widgets/profiledisplaypanel.h
        include/project/modelannotations.h
        include/plot/profilesectionseries.h
        include/plot/meshprofiletrackswidget.h
        include/plot/meshprofileserieseditor.h
        include/plot/profilesection.h
        include/plot/meshprofilesampler.h
        include/plot/rasterprofilesampler.h
        include/plot/meshprofileplotwidget.h
        include/plot/meshprofileplotoptions.h
        include/plot/profilesourcefetcher.h
        include/plot/plotattribute.h
        include/plot/numberformat.h
        include/plot/axisnumberformat.h
        include/plot/chartproperties.h
        include/plot/utctimeaxis.h
        include/plot/seriesstatistics.h
        include/plot/rainfallseriesmodel.h
        include/plot/seriesstyle.h
        include/plot/seriesstyleobject.h
        include/plot/fitmetrics.h
        include/plot/irunlayer.h
        include/plot/resultdescriptor.h
        include/plot/comparisonplotmodel.h
        include/plot/seriesdataexport.h
        include/plot/swmmoutrunlayer.h
        include/plot/gpkgrunlayer.h
        include/plot/mesh2drunlayer.h
        include/plot/gwnetworkexchangesource.h
        include/results/gwledgermodel.h
        include/results/sigmacolumnmodel.h
        include/plot/groundwatersectionstyle.h
        include/plot/groundwatersectionpainter.h
        include/plot/meshattributesource.h
        include/results/runspeciescatalog.h
        include/results/meshregionaggregate.h
        include/results/resulttable.h
        include/plot/pollutantload.h
        include/plot/reportseries.h
        include/plot/seriesintegration.h
        include/plot/observedcsvrunlayer.h

        # ── Layers ───────────────────────────────────────────────────────────
        include/layers/openswmmvislayer.h
        include/layers/scenesurface.h
        include/layers/tilepyramidlayer.h
        include/layers/gisvectorlayer.h
        include/layers/timeserieslayer.h
        include/ui/panels/timeserieslayerbrowser.h
        include/timeseries/timeseriesdataset.h
        include/timeseries/timeseriesstore.h
        include/plot/timeseriesrunlayer.h
        include/timeseries/timeseriesassignment.h
        include/ui/dialogs/timeseriesassignmentdialog.h
        # Editable feature layers (MESH_DIALOG_TABS_AND_FEATURE_LAYERS_PLAN
        # 2026-09-07 §3). featuregeometry / featuretypes / featurestore are
        # leaf modules — Qt + GDAL only, no layer or UI dependency — so they
        # can also be linked into a leaf unit test without the full-app
        # closure. featurestore.cpp is the repository's first OGR write path.
        include/feature/featuregeometry.h
        include/feature/featuretypes.h
        include/feature/featureroles.h
        include/feature/footprints.h
        include/feature/featurestore.h
        include/layers/featurelayer.h
        include/map/featurecommands.h
        include/map/tools/maptoolfeaturedraw.h
        include/map/tools/maptoolfeatureedit.h
        include/ui/dialogs/newfeaturelayerdialog.h
        include/ui/dialogs/featurefieldeditor.h
        include/ui/panels/featurelayerpanel.h
        include/ui/panels/featurefielddelegate.h
        include/layers/gisobjectref.h
        include/layers/gisvectorsymboladapter.h
        include/layers/gisrasterlayer.h
        include/layers/wcslayer.h
        include/layers/wmslayer.h
        include/layers/wmtslayer.h
        include/layers/swmm_category.h
        include/layers/wfslayer.h
        include/layers/swmmmodellayer.h
        include/layers/nodecoupling2d.h
        include/layers/swmmelementsymboladapter.h
        include/layers/hydrographmodels.h
        include/layers/speciesattributes.h
        include/layers/swmmresultslayer.h
        include/layers/tabulardatalayer.h
        include/layers/unavailablelayer.h
        include/layers/xyztilelayer.h
        include/layers/annotationtextitem.h
        include/layers/annotationfeatures.h
        include/layers/annotationlayer.h
        include/layers/modellabelslayer.h
        include/layers/modelbackdroplayer.h

        # ── Map / GIS ────────────────────────────────────────────────────────
        include/map/spatialreferencesystem.h
        include/map/mapextent.h
        include/map/crsmanager.h
        include/map/mapcanvas.h
        include/map/imapsurface.h
        include/map/mapsurfacenotifier.h
        include/map/maprenderjob.h
        include/map/channelmeshadoptioncommand.h
        include/map/mapundostack.h
        # Object-creation defaults applied by the Add*Commands (see
        # workplans/OBJECT_CREATION_DEFAULTS_PLAN_2026-08-03.md).
        include/map/objectdefaultsapplier.h
        # FEATURE_LAYER_TO_SWMM_IMPORT — import-specific undo commands.
        include/map/importcommands.h

        # ── 3D scene (workplans/3D_GLOBE_VIEWER_PLAN_2026-12-05.md) ─────────
        include/scene/scenemath.h
        include/scene/geoframe.h
        include/scene/scenecameramodel.h
        include/scene/tilepyramid.h
        include/scene/scenenavigationcontroller.h
        include/scene/globetilegeometry.h
        include/scene/globerenderer.h
        include/scene/globesceneitem.h
        include/scene/basemaptilesource.h
        include/scene/drapelayers.h
        include/scene/globeview.h
        include/scene/heightfield.h
        include/scene/meshbed.h
        include/scene/meshlabels.h
        include/scene/surfacekind.h
        include/scene/terraindisplaymodel.h
        include/scene/terraintilesource.h
        include/scene/losslesswebp.h
        include/scene/sceneoverlaywidget.h
        include/scene/modelmarker.h
        include/scene/sceneviewactions.h
        # Undoable per-cell 2D mesh attribute edits (toolbar / panel / dialog).
        include/map/meshcommands.h
        # Slice BB Phase 8.6.16 — QUndoCommand for per-class renderer edits.
        include/map/legendclasseditcommands.h
        # Gap B1 — canonical legend-content helpers shared by both legend views.
        include/map/legendcontent.h
        include/map/legendstyleundorecorder.h
        include/map/openswmmvisgraphicsview.h
        include/map/openswmmvisscene.h
        include/map/graphicsitems.h
        include/map/scalebarsettings.h
        include/map/snapengine.h
        include/map/swmmlayeritem.h
        include/map/swmmlayerqsgrenderer.h
        include/map/swmm2dmeshqsgrenderer.h
        include/map/swmm2dresultsqsgrenderer.h
        include/map/profilepathoverlay.h
        include/map/selectionbeaconoverlay.h
        include/map/meshprofileoverlay.h

        # ── Map tools ────────────────────────────────────────────────────────
        include/map/tools/maptool.h
        include/map/tools/maptoolprofilemarker.h
        include/map/tools/maptoolpan.h
        include/map/tools/maptoolzoom.h
        include/map/tools/maptoolmeasure.h
        include/map/tools/maptoolselect.h
        include/map/tools/maptoolselectpolygon.h
        include/map/tools/maptoolplotpick.h
        # Capture-node picker: one-shot node pick tool + the session that
        # swaps it in and restores the previous tool.
        include/map/tools/maptooldrawbox.h
        include/map/tools/maptoolpicknode.h
        include/map/nodepicksession.h
        include/map/tools/maptoolpick2dcells.h
        include/map/tools/maptoolmeshprofile.h
        include/map/tools/maptoolparticlerelease.h
        include/map/tools/maptoolmeshselectvertex.h
        include/map/tools/maptoolmeshselectedge.h
        include/map/tools/maptoolidentify.h
        include/map/tools/maptooladdnode.h
        include/map/tools/maptooladdvirtualnode.h
        include/map/tools/conduitsplitpick.h
        include/map/tools/maptooladdinletnode.h
        include/map/tools/maptooladdlink.h
        include/map/tools/maptooladdgage.h
        include/map/tools/maptooladdsubcatchment.h
        include/map/tools/maptooladdtext.h
        include/map/tools/maptoolselectprofile.h

        # ── Project / workspace ──────────────────────────────────────────────
        include/project/openswmmvisworkspace.h
        include/project/openswmmvisworkspacemodel.h
        include/project/openswmmvissession.h
        include/project/examplesseeder.h
        include/project/projectserializer.h
        include/project/saveaspathnormalizer.h
        include/project/swmmvisproject.h

        # ── Plugins (engine plugin SDK bridge) ───────────────────────────────
        include/layers/swmm2dmeshlayer.h
        include/layers/swmm2dresultslayer.h
        include/io/mesh2dh5reader.h
        include/io/mesh2dresultsexport.h
        include/io/rptparser.h
        include/io/timeseriesparse.h
        include/io/gdaldrivers.h
        include/io/rastergeoref.h
        # Right-click Export (FEATURE_LAYER_ROLES_AND_FIELDS_PLAN 2026-09-30 §8):
        # the widget-free writer and its two collectors.
        include/io/vectorexport.h
        include/io/swmmexport.h
        include/io/meshexport.h

        # ── Curve (Slice BQ Phase 6.7.1) ─────────────────────────────────────
        include/curve/curveprovider.h
        include/curve/curveregistry.h
        include/curve/curveundocommands.h

        # ── Pattern (Slice BQ Phase 6.7.2) ───────────────────────────────────
        include/pattern/patternprovider.h
        include/pattern/patternregistry.h
        include/pattern/patternundocommands.h

        # ── Controls (Slice BR Phase 6.8.1/2) ────────────────────────────────
        include/controls/controlruleprovider.h
        include/controls/controlruleregistry.h
        include/controls/ruleheader.h
        include/controls/rulesyntaxhighlighter.h
        include/controls/rulevalidator.h
        include/ui/models/rulelistmodel.h
        include/ui/widgets/rulecodeeditor.h
        include/ui/dialogs/ruleseditordialog.h

        # ── Climatology ([TEMPERATURE]/[EVAPORATION]/[ADJUSTMENTS]) ───────────
        include/ui/dialogs/climatologydialog.h
        include/ui/dialogs/heatconfigdialog.h
        include/ui/dialogs/initialbedqualitydialog.h
        include/ui/dialogs/wateragesourcesdialog.h
        include/ui/dialogs/initialqualitydialog.h
        include/ui/dialogs/reactionsystemeditordialog.h
        include/ui/widgets/reactionexpressionedit.h

        # ── Transect (Slice BQ Phase 6.7.4) ──────────────────────────────────
        include/transect/transectprovider.h
        include/transect/transectregistry.h
        include/transect/transectundocommands.h
        include/ui/models/transectlistmodel.h
        include/ui/models/transectstationtablemodel.h
        include/ui/widgets/transectchartview.h
        include/ui/dialogs/transectpropertybag.h
        include/ui/dialogs/transecteditordialog.h

        # ── Section geometry editor (issue #15) ─────────────────────────────
        include/sectiongeometry/sectiongeometryprovider.h
        include/sectiongeometry/sectiongeometryregistry.h
        include/sectiongeometry/sectiongeometryundocommands.h
        include/sectiongeometry/sectionconversion.h
        include/sectiongeometry/sectionboundaryio.h
        include/sectiongeometry/sectionboundarygis.h
        include/ui/models/sectionvertextablemodel.h
        include/ui/sectionview/sectiongeometrysnap.h
        include/ui/sectionview/sectiongeometrycanvas.h
        include/ui/sectionview/sectiondepthscrubber.h
        include/ui/sectionview/sectionstatusstrip.h
        include/ui/widgets/sectionpropertieschartview.h
        include/ui/sectionview/sectiongeometryeditor.h
        include/ui/sectionview/sectiongisimportdialog.h
        include/ui/sectionview/parametricsection.h
        include/ui/sectionview/xsectdimensionhandles.h
        include/ui/sectionview/sectionpoints.h
        include/ui/sectionview/transectpoints.h
        include/ui/sectionview/shapepoints.h
        include/ui/sectionview/streetsection.h

        # ── Street ([STREETS] parametric cross-sections) ─────────────────────
        include/street/streetprovider.h
        include/street/streetregistry.h
        include/ui/models/streetlistmodel.h
        include/ui/dialogs/streeteditordialog.h

        # ── Pollutant ([POLLUTANTS]) ─────────────────────────────────────────
        include/pollutant/pollutantprovider.h
        include/pollutant/pollutantregistry.h
        include/ui/models/pollutantlistmodel.h
        include/ui/dialogs/pollutanteditordialog.h

        # ── Land use ([LANDUSES]) ────────────────────────────────────────────
        include/landuse/landuseprovider.h
        include/landuse/landuseregistry.h
        include/ui/models/landuselistmodel.h
        include/ui/models/qualityfunctiontablemodels.h
        include/ui/dialogs/landuseeditordialog.h

        # ── Aquifer ([AQUIFERS]) ─────────────────────────────────────────────
        include/aquifer/aquiferprovider.h
        include/aquifer/aquiferregistry.h
        include/ui/models/aquiferlistmodel.h
        include/ui/dialogs/aquifereditordialog.h

        # ── Snowpack ([SNOWPACKS]) ───────────────────────────────────────────
        include/snowpack/snowpackprovider.h
        include/snowpack/snowpackregistry.h
        include/ui/models/snowpacklistmodel.h
        include/ui/dialogs/snowpackeditordialog.h

        # ── Inlet ([INLETS]) ─────────────────────────────────────────────────
        include/inlet/inletprovider.h
        include/inlet/inletregistry.h
        include/inlet/inletundocommands.h
        include/ui/models/inletlistmodel.h
        include/ui/models/meshrecipemodel.h
        include/ui/dialogs/inletpropertybag.h
        include/ui/dialogs/inleteditordialog.h
        include/ui/widgets/inletdrawingview.h

        # ── LID control ([LID_CONTROLS]) ─────────────────────────────────────
        include/lid/lidcontrolprovider.h
        include/lid/lidcontrolregistry.h
        include/ui/models/lidnodelayermodel.h
        include/ui/models/lidcontrollistmodel.h
        include/ui/dialogs/lidcontroleditordialog.h
        # AQUIFER_GROUNDWATER_EXCHANGE G4/G5 — groundwater exchange editor
        include/ui/dialogs/groundwaterexchangedialog.h
        include/ui/properties/groundwatersummary.h
        include/ui/properties/propertyrows.h
        include/layers/gwsourcesummary.h

        # ── User flags ([USER_FLAGS] / [USER_FLAG_VALUES]) ───────────────────
        include/ui/models/userflagsmodel.h
        include/ui/models/maptoolsmodel.h
        include/ui/dialogs/userflagsdialog.h
        include/ui/dialogs/userflagvaluesdialog.h
        include/ui/properties/userflagseditref.h
        include/ui/properties/userflagseditbutton.h
        include/ui/properties/initialqualityeditref.h
        include/ui/properties/initialqualityeditbutton.h

        # ── Timeseries (Slice BQ Phase 6.7.3) ────────────────────────────────
        include/timeseries/timeseriesprovider.h
        include/timeseries/timeseriesregistry.h
        include/timeseries/timeseriesseriescommands.h
        include/timeseries/timeseriesundocommands.h
        include/mesh/dtmsampler.h
        include/mesh/dtmraster.h
        include/mesh/burnedrasterwriter.h
        include/mesh/channelburnexport.h
        include/mesh/channelburnmesh.h
        include/mesh/meshcavity.h
        include/mesh/meshedgebcremap.h
        include/mesh/channelburn.h
        include/mesh/channelburnboundary.h
        include/mesh/channelburnlattice.h
        include/mesh/channelburnnetwork.h
        include/mesh/channelburnprofile.h
        include/mesh/channelburnselector.h
        include/mesh/meshautocouple.h
        include/mesh/meshboundarygraph.h
        include/mesh/meshenginesync.h
        include/mesh/meshstagecache.h
        include/mesh/boundaryconditioning.h
        include/mesh/terrainsizefield.h
        include/mesh/terrainerrorfield.h
        include/mesh/meshhierarchicalrefinement.h
        include/mesh/terrainlocalcopy.h
        include/mesh/terrainbreaklines.h
        include/mesh/meshhoverprobe.h
        include/mesh/meshobjectref.h
        include/mesh/corridorsource.h
        include/plugins/filefilterregistry.h

        # ── Output (Slice QA) ────────────────────────────────────────────────
        include/output/outputstatsregistry.h
        include/layers/traceanalysislayer.h
        include/layers/particletracelayer.h
        include/output/particletracecontroller.h
        include/ui/dialogs/traceanalysisdialog.h
        include/output/tracecontroller.h
        include/output/tracedata.h
        include/output/traceanalysisstore.h
        include/output/particletracesolver.h
        include/output/particletracerun.h
        include/output/particletracefile.h
        include/output/particletracereport.h
        include/output/particletracejob.h
        include/io/hdf5lock.h

        # ── Simulation ───────────────────────────────────────────────────────
        include/simulation/runpathresolver.h
        include/simulation/simulationrunner.h
        include/simulation/runparticipantslot.h
        include/simulation/checkpointmodel.h
        include/simulation/runpathlease.h
        include/ui/dialogs/checkpointsdialog.h
        include/simulation/checkpointworker.h
        include/simulation/simulationstatusmodel.h

        # ── Section view (Slice SP — vector section / profile diagrams) ──────
        include/ui/sectionview/xsectsampler.h
        include/ui/sectionview/sectiondiagram.h
        include/ui/sectionview/sectionpreviewwidget.h
        include/ui/sectionview/sectionmodelbuilders.h
        include/ui/sectionview/lidlayerdiagram.h
        include/ui/sectionview/aquiferdiagram.h
        include/ui/sectionview/culverticonrenderer.h
        include/ui/dialogs/culvertcodedialog.h
        include/ui/sectionview/xsecticonrenderer.h

        # ── UI utilities ─────────────────────────────────────────────────────
        include/ui/util/externalcolumnfile.h
        include/ui/util/externalcolumnfilecore.h
        include/ui/util/fileopendialog.h
        include/ui/util/figurecapture.h
        include/ui/util/tableclipboard.h

        # ── UI panels ────────────────────────────────────────────────────────
        include/ui/panels/attributedelegates.h
        include/ui/panels/propertiespanel.h
        include/ui/panels/particletracedock.h
        include/ui/panels/particletracepanel.h
        include/ui/panels/sectionviewpanel.h
        include/ui/panels/groundwaterchemistrypage.h
        include/ui/panels/groundwaterfeaturespage.h
        include/ui/panels/groundwaterpanel.h
        include/ui/panels/groundwaterundo.h
        include/ui/panels/groundwaterpanelwidgets.h
        include/ui/sectionview/aquifercolumnview.h
        include/ui/panels/attributetablepanel.h
        include/ui/panels/layertreepanel.h
        include/ui/panels/layertreecategories.h
        include/ui/panels/layertreetargets.h
        include/ui/panels/objectbrowserpanel.h
        include/ui/panels/dataobjectattributetablemodel.h
        include/ui/panels/meshattributetablemodel.h
        include/ui/panels/meshaggregateselection.h
        include/ui/panels/swmmattributetablemodel.h
        include/ui/panels/swmmobjecttreemodel.h
        include/ui/panels/tabulardatatablemodel.h
        include/ui/panels/curvepointtablemodel.h
        include/ui/panels/patternfactortablemodel.h
        include/ui/panels/timeserieslistmodel.h
        include/ui/panels/timeseriestablemodel.h
        include/ui/panels/overviewmappanel.h
        # Slice BB Phase 8.6.11 / 8.6.16 — dockable per-class legend / style editor.
        include/ui/panels/plotpanelview.h
        include/ui/panels/plotdock.h
        include/ui/panels/legenddock.h
        include/ui/panels/scenariospanel.h
        include/ui/panels/changestyle.h
        include/ui/panels/scenariochangespanel.h
        include/ui/panels/controlactionspanel.h
        include/ui/panels/changedetailspanel.h
        include/ui/panels/scenariocomparebar.h
        include/ui/panels/follownotice.h
        include/ui/panels/sidebysideview.h
        include/map/scenariochangesoverlay.h
        include/ui/panels/resultdeltasbar.h
        include/map/resultdeltasoverlay.h
        include/map/controlactionlabel.h
        # Slice Z.18 — always-open layer-styling editor dock.
        include/ui/panels/layerstylingdock.h
        # I2 — an imagery layer's Symbology: where it is draped in 3D.
        include/ui/panels/imagerysymbologypanel.h

        # ── UI models (Slice BB Phase 8.6.16) ────────────────────────────────
        include/ui/models/legendlayertreemodel.h
        include/ui/models/legenditemtreemodel.h

        # ── UI delegates (Slice BB Phase 8.6.16) ─────────────────────────────
        include/ui/delegates/datetimedelegate.h
        include/ui/delegates/legendcolordelegate.h
        include/ui/delegates/numberformatpropertydelegate.h

        # ── UI property adapters (Slice Z.5.3 / AG.3) ────────────────────────
        include/ui/properties/xsectshapegeom.h               # shared shape/geom metadata
        include/ui/properties/xsectrecord.h                  # whole-section Undo record
        include/ui/properties/swmmlinkpropertyadapter.h
        include/ui/properties/swmmnodepropertyadapter.h
        include/ui/properties/swmmsubcatchpropertyadapter.h
        include/ui/properties/meshvertexpropertyadapter.h    # §V.VF
        include/ui/properties/meshedgepropertyadapter.h      # §V.VF
        include/ui/properties/meshtrianglepropertyadapter.h  # §V.VF

        # ── Compound editor cell widget (Slice DB.2) ─────────────────────────
        include/ui/properties/nodecompoundeditref.h
        include/ui/properties/nodecompoundeditbutton.h
        # Phase 3 — subcatchment compound editor (land use / GW / LID)
        include/ui/properties/subcatchcompoundeditref.h
        include/ui/properties/subcatchcompoundeditbutton.h

        # ── Link compound editor cell widget (Slice SC.1) ────────────────────
        include/ui/properties/linkcompoundeditref.h
        include/ui/properties/linkcompoundeditbutton.h

        # ── Culvert code cell (ATTRIBUTE_EDITOR_WIRING Phase 0; the chooser) ─
        include/ui/properties/culvertcodes.h
        include/ui/properties/culvertcoderef.h
        include/ui/properties/culvertconduit.h
        include/ui/properties/culvertcodeeditbutton.h
        include/ui/properties/linkendpointref.h
        include/ui/properties/linkendpointcombobox.h

        # ── Rain gage recording-interval H:MM combo (DA.2 parity) ───────────
        include/ui/properties/rainintervalref.h
        include/ui/properties/rainintervalcombobox.h

        # ── Data-object picker cell widget (Slice DA.4.3) ───────────────────
        include/ui/properties/dataobjectref.h
        include/ui/properties/dataobjectpickereditor.h

        # ── Non-spatial Data Object property adapters (Slice DA.2) ──────────
        include/ui/properties/swmmdataobjectpropertyadapter.h
        include/ui/properties/swmmaquiferpropertyadapter.h
        include/ui/properties/swmmcontrolrulepropertyadapter.h
        include/ui/properties/swmmcurvepropertyadapter.h
        include/ui/properties/swmmhydrographpropertyadapter.h
        include/ui/properties/swmminletpropertyadapter.h
        include/ui/properties/swmmlandusepropertyadapter.h
        include/ui/properties/swmmlidcontrolpropertyadapter.h
        include/ui/properties/swmmpatternpropertyadapter.h
        include/ui/properties/swmmpollutantpropertyadapter.h
        include/ui/properties/swmmraingagepropertyadapter.h
        include/ui/properties/swmmsnowpackpropertyadapter.h
        include/ui/properties/swmmstreetpropertyadapter.h
        include/ui/properties/swmmtimeseriespropertyadapter.h
        include/ui/properties/swmmtransectpropertyadapter.h

        # ── Property editor framework (Slice BM) ─────────────────────────────
        include/ui/properties/ipropertyeditor.h
        include/ui/properties/propertyeditorregistry.h

        # ── UI editors (Slice BM.0-Browse-Edit) ──────────────────────────────
        include/ui/editors/comprehensiveeditorregistry.h
        include/ui/editors/dataobjectdraftsession.h

        # ── Connections ──────────────────────────────────────────────────────
        include/connections/basemapconnection.h
        include/connections/basemapconnectionstore.h

        # ── UI action registry (UI redesign P1) ──────────────────────────────
        include/ui/actioncatalog.h
        include/ui/actionregistry.h
        include/ui/mdiworkspacechrome.h

        # ── UI theme (UI redesign P2/P3) ─────────────────────────────────────
        include/ui/theme/themetokens.h
        include/ui/theme/thememanager.h
        include/ui/theme/reducedmotion.h
        include/platform/systemaccessibility.h
        include/ui/theme/themehelpers.h
        # Review A-01: accessibility interfaces for custom-drawn widgets.
        include/ui/accessibility/customaccessible.h
        include/ui/theme/iconfactory.h
        include/ui/theme/chromestyle.h
        include/ui/theme/tooltipformatter.h

        # ── UI toolbars ──────────────────────────────────────────────────────
        include/ui/toolbars/compacttoolbarcontroller.h
        include/ui/toolbars/mesheditingtoolbar.h
        include/ui/toolbars/ribboncompactor.h
        include/ui/toolbars/ribbongroup.h
        include/ui/toolbars/ribbonlayoutsolver.h
        include/ui/toolbars/ribbonsplitbutton.h
        include/ui/toolbars/terraintoolbar.h
        include/ui/toolbars/viewtoolbar.h

        # ── UI widgets ───────────────────────────────────────────────────────
        include/ui/widgets/commandpalette.h
        include/ui/widgets/commandpalettelauncher.h
        include/ui/widgets/nodecouplingselector.h
        include/ui/widgets/commandpalettemodel.h
        include/ui/widgets/shortcuteditorwidget.h
        include/ui/widgets/basemaphttpheaderswidget.h
        include/ui/widgets/profilelayerpanel.h
        include/ui/widgets/seriesstyleeditor.h
        include/ui/widgets/perattributethemingwidget.h
        include/ui/widgets/legendoverlay.h
        include/ui/widgets/maplegendcard.h
        include/ui/widgets/maptoolsoverlay.h
        include/ui/widgets/overlaychrome.h
        include/ui/widgets/viewcontrolsoverlay.h
        include/ui/widgets/onlineterrainprompt.h
        include/ui/dialogs/onlineterrainrasterdialog.h
        include/scene/onlineterrainraster.h
        include/ui/widgets/planlockchip.h
        include/ui/widgets/groundwaterdisplaypopup.h
        include/ui/widgets/scalarpickerpopup.h
        include/ui/widgets/terrainpopover.h
        include/ui/widgets/sunpopover.h
        include/ui/widgets/viewreadout.h
        include/ui/widgets/playbackstrip.h
        include/ui/widgets/timeoverlay.h
        include/ui/widgets/interactivechartview.h
        include/ui/widgets/cursorwindowslider.h
        include/ui/widgets/chartaxisformatcontroller.h
        include/ui/widgets/timeserieseditchartview.h
        include/ui/widgets/curveeditchartview.h
        include/ui/widgets/patterneditchartview.h
        include/ui/widgets/attributepickermenu.h
        include/ui/widgets/rangeslider.h
        include/ui/widgets/statssummarypanel.h
        include/ui/widgets/labeledcontrols.h
        include/ui/widgets/fractionaltimespan.h
        include/ui/widgets/treatmentexpressionedit.h
        include/ui/widgets/gwfexpressionedit.h
        # Slice BB-α — color-ramp combobox with gradient-swatch dropdown.
        include/ui/widgets/colorrampcombobox.h
        # Slice US.1 — shared classification editor (UNIFIED_STYLING plan S1).
        include/ui/widgets/classificationeditor.h
        # Color-swatch table cell shared by the classification editor and
        # the raster paletted class table.
        include/ui/widgets/colorcelldelegate.h
        # Category class table of the mesh Cell Fill tab (show / color / value / label / count).
        include/ui/widgets/meshcategoryclasseditor.h
        # Slice D1-a — ClassificationScheme property-grid cell editor + the
        # style-grid delegate factory (MESH_SUBLAYER_CLASSIFICATION_UI_PLAN).
        include/ui/widgets/classificationschemecelleditor.h
        include/ui/widgets/stylepropertydelegate.h
        # Phase GG0d — mesh generation region-defaults table (INTEGRATED2D_GW
        # GUI plan §3.3), extracted so buildUi() does not grow further (§7).
        include/ui/widgets/meshregiondefaultswidget.h
        include/ui/widgets/meshrunlogwidget.h
        include/ui/widgets/meshconstraintsourceswidget.h
        include/ui/widgets/meshconstraintpreviewwidget.h
        include/ui/widgets/corridorsourceswidget.h
        # Interface modernization V6 — the Welcome tab's page (a view; SWMMVis feeds it).
        include/ui/widgets/welcomepage.h
        include/ui/widgets/flowlayout.h

        # ── Dialogs ──────────────────────────────────────────────────────────
        # Shared confirm → convert → summary flow for node/link type changes.
        include/ui/dialogs/typeconversionflow.h
        include/ui/dialogs/addbasemapdialog.h
        include/ui/dialogs/crsselectiondialog.h
        include/ui/dialogs/crschangedialog.h
        include/ui/dialogs/aboutdialog.h
        include/ui/dialogs/mesh2daquifermodel.h
        include/ui/dialogs/meshsnowdialog.h
        include/ui/models/meshsnowmodel.h
        include/ui/models/snowclimatesettings.h
        include/simulation/snowledger.h
        include/ui/dialogs/mesh2dgroundwaterdialog.h
        include/ui/dialogs/mesh2dgwsourcemodel.h
        include/ui/dialogs/mesh2dsectionroweditor.h
        include/ui/dialogs/frozengroundrowmodel.h
        include/ui/dialogs/frozengrounddialog.h
        include/ui/dialogs/mesh2dsectionrowmodel.h
        include/ui/dialogs/mesh2dsurfacequalitydialog.h
        include/ui/dialogs/mesh2dboundaryqualitymodel.h
        include/ui/dialogs/assignraingagesdialog.h
        include/ui/dialogs/meshattributeassigndialog.h
        include/ui/dialogs/selectbylocationdialog.h
        include/ui/dialogs/infilassigntoselectiondialog.h
        include/ui/dialogs/meshgenerationdialog.h
        include/ui/dialogs/remap1d2ddialog.h
        include/ui/dialogs/roofdeliverydialog.h
        include/ui/dialogs/rooffootprintsdialog.h
        include/ui/dialogs/channelburndialog.h
        include/ui/dialogs/nodecompoundeditdialog.h
        include/ui/dialogs/subcatchcompoundeditdialog.h
        include/ui/dialogs/linkcompoundeditdialog.h
        include/ui/dialogs/inletjunctionsetupdialog.h
        include/ui/dialogs/hydrographgroupeditor.h
        include/ui/dialogs/newprojectdialog.h
        include/ui/dialogs/aiproviderspage.h
        include/ui/dialogs/installedextensionspage.h
        include/ui/dialogs/pluginsdialog.h
        include/ui/dialogs/registryconsentdialog.h
        include/ui/dialogs/registryinstalldialog.h
        include/ui/dialogs/preferencesdialog.h
        # Object Defaults preferences page (self-contained widget).
        include/ui/dialogs/objectdefaultspage.h
        include/ui/dialogs/simulationoptionsdialog.h
        include/ui/dialogs/simoptions/enginecapabilities.h
        include/ui/dialogs/simoptions/simoptionscontext.h
        include/ui/dialogs/simoptions/simoptionspage.h
        include/ui/dialogs/simoptions/datespage.h
        include/ui/dialogs/simoptions/filespage.h
        include/ui/dialogs/simoptions/hydraulicspage.h
        include/ui/dialogs/simoptions/meshpage.h
        include/ui/dialogs/simoptions/modelspage.h
        include/ui/dialogs/simoptions/computebackendmodel.h
        include/ui/dialogs/simoptions/performancepage.h
        include/ui/dialogs/simoptions/qualitypage.h
        include/ui/dialogs/simoptions/ardtransportmodels.h
        include/ui/dialogs/simoptions/rainfall2dtags.h
        include/ui/dialogs/simoptions/spatialpage.h
        include/ui/dialogs/simoptions/titlenotespage.h
        include/ui/dialogs/simoptions/twodpage.h
        include/ui/dialogs/hotstartsavesmodel.h
        include/ui/dialogs/pathbrowsedelegate.h
        include/ui/dialogs/pluginstablemodel.h
        include/ui/dialogs/processcomponentsmodel.h
        include/ui/dialogs/comparisonplotdialog.h
        include/ui/dialogs/rainfallvisualizationdialog.h
        include/ui/dialogs/comparisonpairsdialog.h
        include/ui/dialogs/plotvariablepickerdialog.h
        include/ui/dialogs/chartpropertiesdialog.h
        # Slice BB Phase 8.6.16 — legend right-click "Properties…" dialog.
        include/ui/dialogs/legendpropertiesdialog.h
        # Slice U-2 — ILayerStyleSubject interface for the unified
        # LayerStyleDialog. Each layer surfaces its styleable subjects
        # (sublayers, kind-symbols, raster-renderer config, etc.) via
        # OpenSWMMVisLayer::styleSubjects().
        include/ui/dialogs/ilayerstylesubject.h
        include/ui/dialogs/istyleeditorwidget.h
        include/ui/dialogs/irendererpanel.h
        include/ui/dialogs/symbologytab.h
        include/ui/dialogs/labelstab.h
        # VS.5/VS.11 — Temporal/Mask/AuxStorage/Joins/Diagrams tab widgets
        # removed (deferred-feature tabs dropped from the layer dialog).
        include/ui/dialogs/stylemanagerdialog.h
        include/ui/dialogs/kindtreesymbologypanel.h
        include/ui/dialogs/layerstyledialog.h
        include/ui/dialogs/sublayerselectiondialog.h
        # FEATURE_LAYER_TO_SWMM_IMPORT — feature layer → SWMM objects
        # import dialog (workplans/FEATURE_LAYER_TO_SWMM_IMPORT_DIALOG_
        # PLAN_2026-07-18.md).
        include/ui/dialogs/import/importtargetregistry.h
        include/ui/dialogs/import/importmapping.h
        include/ui/dialogs/import/importplan.h
        include/ui/dialogs/import/importplanning.h
        include/ui/dialogs/import/importdefaults.h
        include/ui/dialogs/import/featurelayerimporter.h
        include/ui/dialogs/import/importmappingmodel.h
        include/ui/dialogs/import/importpreviewmodel.h
        include/ui/dialogs/import/importfeaturelayerdialog.h
        # Slice Z.2 — Rule-as-ILayerStyleSubject adapter
        # (RENDERING_RULE_MODEL_PLAN.md).
        include/ui/dialogs/rulestylesubject.h
        # Slice Z.3 — Rule-driven Symbology tab widget.
        include/ui/dialogs/rulesymbologytab.h
        # Slice U-V — custom GIS-themed editor widgets.
        include/ui/dialogs/editors/featurestyleeditor.h
        # SE.1–SE.3 — dedicated editors for the *SymbolStyleAdapter family.
        include/ui/dialogs/editors/symbolstyleeditors.h
        # O2-1 — 2D results layer-level display panel.
        include/ui/dialogs/swmm2dresultsstylepanel.h
        include/ui/dialogs/swmm2dmeshstylepanel.h
        include/ui/dialogs/particletracestylepanel.h
        include/ui/dialogs/particletracereportdialog.h
        # Raster symbology — renderer chooser + classification / paletted /
        # RGB pages for GISRasterLayer.
        include/ui/dialogs/rastersymbologypanel.h
        include/ui/dialogs/sublayertabhelpers.h
        # SE.4 — dedicated editors for the raster / mesh / 2D archetypes.
        include/ui/dialogs/editors/symbolstyleeditors2d.h
        include/ui/dialogs/editors/swmmelementsymboleditor.h
        include/ui/dialogs/editors/gisvectorsymboleditor.h
        include/ui/dialogs/editors/kindrendererpanel.h
        include/ui/dialogs/editors/flowarroweditor.h
        include/ui/dialogs/editors/sizechanneleditor.h
        # Slice US.1 — classification bindings (UNIFIED_STYLING plan S1).
        include/ui/dialogs/editors/classificationbindings.h
        include/ui/dialogs/editors/markershapeeditor.h
        include/ui/widgets/colorbutton.h
        include/ui/widgets/sunpositionthumb.h
        include/ui/widgets/labelconfigeditor.h
        include/ui/dialogs/labelexpressiondialog.h
        include/ui/widgets/dashstylecombo.h
        include/ui/widgets/markershapecombo.h
        include/ui/widgets/stylepreviewswatch.h
        include/ui/widgets/relativepathpicker.h
        include/ui/dialogs/dialoglayoutpersistence.h
        include/ui/dialogs/dialoglayoutwatcher.h
        include/ui/dialogs/dialogregistry.h
        include/ui/dialogs/curveeditordialog.h
        include/ui/dialogs/patterneditordialog.h
        include/ui/dialogs/timeserieseditordialog.h
        include/ui/dialogs/colorrampeditordialog.h
        include/ui/dialogs/mesh2dresultsexportdialog.h
        include/ui/dialogs/exportlayerdialog.h
        include/ui/dialogs/statisticsdashboarddialog.h
        include/ui/dialogs/statusreportdialog.h
        include/ui/dialogs/tabularresultsdialog.h
        include/ui/dialogs/scatterplotdialog.h
        include/ui/dialogs/customreportdialog.h
        include/ui/dialogs/textlayersdialog.h
        include/ui/dialogs/annotationstyledialog.h
        include/ui/dialogs/calibrationdatadialog.h
        include/ui/dialogs/profilepathpickerdialog.h
        include/ui/dialogs/profileplotdialog.h
        include/ui/dialogs/profileoptionsdialog.h
        include/ui/dialogs/meshprofileplotdialog.h
        include/ui/dialogs/rasterprofileplotdialog.h
        include/ui/dialogs/profilesourcestyleadapter.h
        include/ui/dialogs/wmsconnectiondialog.h
        include/ui/dialogs/wmtsconnectiondialog.h
        include/ui/dialogs/licenseagreementdialog.h

        # ── Source files ─────────────────────────────────────────────────────
        src/main.cpp

        # App
        src/swmmvis.cpp
        src/swmmvisactions.cpp
        src/swmmvishistory.cpp
        src/swmmvisapplication.cpp
        src/swmmvisprojectwindow.cpp
        src/swmmvissplashscreen.cpp

        # Core
        src/core/measurementunitmanager.cpp
        src/core/openswmmvislogmessage.cpp
        src/core/preferencesmanager.cpp
        src/core/linkrenderingprefs.cpp
        src/core/noderenderingprefs.cpp
        src/core/meshbcrenderingprefs.cpp
        src/core/selectionrenderingprefs.cpp
        src/core/queryparser.cpp
        src/core/unitsystem.cpp
        src/core/loadprogress.cpp
        src/core/crsreproject.cpp
        src/core/swmmidentifier.cpp
        src/core/gageassignment.cpp
        src/core/gageblend.cpp
        src/core/gisdatapaths.cpp
        src/core/basemapcrypto.cpp

        # Connections
        src/connections/basemapconnectionstore.cpp

        # Selection
        src/selection/selectionmanager.cpp
        src/selection/gisselectionbridge.cpp
        src/selection/selectbylocation.cpp
        src/selection/selectionops.cpp

        # Scenario management
        src/history/scenariohistory.cpp
        src/history/revisiongraphmodel.cpp
        src/history/scenariolistmodel.cpp
        src/history/changesetmodel.cpp
        src/history/patchdigest.cpp
        src/history/exportseriesmodel.cpp
        src/history/patchseriesmodel.cpp
        src/history/scenarioservice.cpp
        src/history/journalrecorder.cpp
        src/history/engineobjectdescriber.cpp
        src/history/patchapplymodel.cpp
        src/history/resultdeltamodel.cpp
        src/history/updateplanmodel.cpp
        src/history/cleanupmodel.cpp
        src/history/exportprojectmodel.cpp
        src/history/controlactionsmodel.cpp
        src/history/combineplanmodel.cpp
        src/history/savedview.cpp

        # Animation
        src/animation/animationcontroller.cpp

        # Render
        src/render/categoricalpalette.cpp
        # Slice BB-α — color-ramp data type + interval binner impls.
        src/render/colorramp.cpp
        src/render/labelconfig.cpp
        # Slice US.B3 — shared label painter impl (UNIFIED_STYLING plan B3).
        src/render/labelpainter.cpp
        src/render/basemaprenderparams.cpp
        src/render/stylefileio.cpp
        src/render/expressionevaluator.cpp
        src/render/intervalbinner.cpp
        # Slice US.1 — shared classification scheme (UNIFIED_STYLING plan S1).
        src/render/classificationscheme.cpp
        # Slice BI Phase 8.13.7-α / 8.13.43-α — DataDefinedScalar impl.
        src/render/datadefined.cpp
        # Slice CTX.1 / CTX.3 — per-(layer,kind) attribute candidate lists.
        src/render/attributecandidates.cpp
        # Slice BI Phase 8.13.6.1 — JSON round-trip impls for the new types.
        src/render/symbollayer.cpp
        src/render/symbolstyle.cpp
        # Gap A1.3 — single archetype-seeded renderer construction path.
        src/render/rendererfactory.cpp
        src/render/legendsymbolitem.cpp
        # Slice BB Phase 8.6.16 — shared model for on-canvas legend chrome.
        src/render/legendoverlaystyle.cpp
        src/render/timeoverlaystyle.cpp
        src/render/mapboxstyle.cpp
        src/render/mapboxchrome.cpp
        src/render/legendlayout.cpp
        src/render/legenditemtree.cpp
        src/render/legendpainter.cpp
        # Slice BI Phase 8.13.6.2 — concrete renderer impls.
        src/render/renderers/singlesymbolrenderer.cpp
        src/render/renderers/graduatedrenderer.cpp
        src/render/renderers/categorizedrenderer.cpp
        src/render/renderers/rulebasedrenderer.cpp
        # Slice Z.9 — UnclassedColorsRenderer impl.
        src/render/renderers/unclassedcolorsrenderer.cpp
        # Slice BI Phase 8.13.6.7 — raster-renderer stub impl.
        src/render/renderers/singlebandpseudocolorrenderer.cpp
        # VS.6 — categorical / paletted raster renderer.
        src/render/renderers/palettedrasterrenderer.cpp
        # Raster symbology — graduated + multiband renderers and factory.
        src/render/renderers/graduatedrasterrenderer.cpp
        src/render/renderers/multibandcolorrenderer.cpp
        src/render/rasterrendererfactory.cpp
        # Slice BI-MK.1 Phase 8.13.40 — per-kind renderer dispatch adapter.
        src/render/multikindrenderer.cpp
        # Slice Z.1 — layer-scope Rule + RuleList (RENDERING_RULE_MODEL_PLAN.md).
        src/render/rule.cpp
        src/render/rulelist.cpp
        # Slice B.6c — SymbolStyleAdapter for Single Symbol Rule editing.
        src/render/symbolstyleadapter.cpp
        # Slice Z.4 — MarkerShape enum + draw helper + MarkerSymbolLayerSpec.
        src/render/markershape.cpp
        src/render/markersymbollayer.cpp
        # Slice Z.5 — LineSymbolLayerSpec + arrow draw helper.
        src/render/linesymbollayer.cpp
        # VS.2 — FillSymbolLayerSpec + fill draw helper (third primitive).
        src/render/fillsymbollayer.cpp
        # Slice Z.5b — polyline perpendicular offset impl.
        src/render/polylineoffset.cpp
        # Slice Z.6 — Raster + TIN Symbol Layer spec impls.
        src/render/rastersymbollayers.cpp
        # Slice Z.7 — animation bin sampler impl.
        src/render/binsampler.cpp
        # Slice Z.11 — Symbol Levels paint-order impl.
        src/render/symbollevels.cpp
        # Slice Z.17-files — .swmm-rule.json I/O impl.
        src/render/rulelistio.cpp
        # Slice Z.17b — QGIS .qml import/export for Rule Lists impl.
        src/render/qmlrulelistio.cpp
        # Slice Z.13-data — TemporalSpec impl.
        src/render/temporalspec.cpp
        # Slice Z.14-data — MaskSpec impl.
        src/render/maskspec.cpp
        # QSG-2D-1M — render stats / LOD policy / chunk index impls.
        src/render/qsg2drenderstats.cpp
        src/render/qsg2dlodpolicy.cpp
        src/render/meshrenderchunkindex.cpp
        # QSG-2D-1M Phase 7 — thread-safe async contour worker.
        src/render/contourjob.cpp
        src/render/resultscalargeometry.cpp
        # QSG-2D-1M Phase 8 — GPU scalar-fill material (ramp LUT texture).
        src/map/scalarfillmaterial.cpp
        src/map/scalarbandmaterial.cpp
        src/map/flowparticlenode.cpp
        # Slice Z.14-paint — runtime clip-path resolver impl.
        src/render/maskclipresolver.cpp
        # Slice Z.15-data — AuxiliaryStorageSpec impl.
        src/render/auxiliarystoragespec.cpp
        # Slice Z.16-data — JoinSpec impl.
        src/render/joinspec.cpp
        # Slice Z.12-data — DiagramSpec impl.
        src/render/diagramspec.cpp
        # Slice U-0 — granular per-Category FeatureSublayer impl. Replaces
        # the four legacy sublayer .cpps.
        src/render/sublayers/feature/featuresublayer.cpp
        # Slice S5 — five 2D sublayer .cpp impls.
        # Cell-data catalog the mesh fill colors by (2026-12-03).
        src/render/meshattributes.cpp
        src/render/sublayers/attributecoloredstyle.cpp
        src/render/sublayers/meshfillsublayer.cpp
        src/render/sublayers/meshedgesublayer.cpp
        src/render/sublayers/meshnodesublayer.cpp
        src/render/sublayers/velocityvectorsublayer.cpp
        src/render/sublayers/flowstreaksublayer.cpp
        src/render/flowparticleribbons.cpp
        src/render/flowparticles.cpp
        src/render/flowparticlefields.cpp
        src/render/flowparticlecontroller.cpp
        src/render/flowparticlemesh.cpp
        src/render/flowparticlelayercontroller.cpp
        src/render/sublayers/isolinesublayer.cpp
        src/render/sublayers/contourbandsublayer.cpp
        src/render/sublayers/resultscalarsublayer.cpp
        src/render/sublayers/resultvectorsublayer.cpp
        src/layers/swmm2dresultvariables.cpp
        src/io/mesh2dvariableexport.cpp
        include/io/mesh2dvariableexport.h
        src/render/sublayers/scalarfillsublayer.cpp
        src/render/sublayers/meshbcsublayer.cpp
        src/render/sublayers/couplednodesublayer.cpp
        src/render/sublayers/coupledcellsublayer.cpp
        src/render/sublayers/watersurfacesublayer.cpp
        src/render/sublayers/groundwatertablesublayer.cpp
        src/render/sublayers/surchargesublayer.cpp
        src/render/sublayers/pipefullnesssublayer.cpp
        src/render/sublayers/groundwatermarkersublayer.cpp
        src/layers/groundwatermapmarkers.cpp
        src/layers/roofdelivery.cpp

        # Plot
        src/plot/profilerouter.cpp
        src/plot/profilebuilder.cpp
        src/plot/profilenetworkadapter.cpp
        src/plot/profilenetworkadapter_model.cpp
        src/plot/profileplotwidget.cpp
        src/plot/profileattributesampler.cpp
        src/plot/profileattributetrackoptions.cpp
        src/plot/profileattributetrackswidget.cpp
        src/plot/profileplotoptions.cpp
        src/assignment/groundwatertransportassignment.cpp
        src/ui/dialogs/surfaceownershipdialog.cpp
        src/assignment/surfaceownership.cpp
        src/ui/dialogs/groundwaterassigndialog.cpp
        src/project/groundwaterrecipestore.cpp
        src/assignment/groundwaterassignment.cpp
        src/assignment/groundwaterreactionlaws.cpp
        src/assignment/groundwaterzones.cpp
        src/assignment/raingageassignment.cpp
        src/assignment/meshassignmentsampling.cpp
        src/assignment/rasterfluxintegration.cpp
        src/assignment/spatialassignment.cpp
        src/project/profilesectionstore.cpp
        src/project/savedprofiles.cpp
        src/project/savedprofilebinding.cpp
        src/project/savedprofilesmodel.cpp
        src/ui/dialogs/savedprofilesdialog.cpp
        src/plot/profileelementmodel.cpp
        src/plot/profiledisplayrows.cpp
        src/ui/widgets/profiledisplaypanel.cpp
        src/project/modelannotations.cpp
        src/plot/profilesectionseries.cpp
        src/io/profilesectionio.cpp
        src/plot/meshprofiletrackswidget.cpp
        src/plot/meshprofileserieseditor.cpp
        src/ui/dialogs/meshprofileplotdialog_series.cpp
        src/plot/meshprofilesampler.cpp
        src/plot/rasterprofilesampler.cpp
        src/plot/meshprofileplotwidget.cpp
        src/plot/meshprofileplotoptions.cpp
        src/plot/profilesourcefetcher.cpp
        src/plot/plotattribute.cpp
        src/plot/numberformat.cpp
        src/plot/axisnumberformat.cpp
        src/plot/chartproperties.cpp
        src/plot/utctimeaxis.cpp
        src/plot/seriesstatistics.cpp
        src/plot/rainfallseriesmodel.cpp
        src/plot/seriesstyle.cpp
        src/plot/seriesstyleobject.cpp
        src/plot/fitmetrics.cpp
        src/plot/seriespairing.cpp
        src/plot/comparisonplotmodel.cpp
        src/plot/seriesdataexport.cpp
        src/plot/resultdescriptor.cpp
        src/plot/swmmoutrunlayer.cpp
        src/plot/gpkgrunlayer.cpp
        src/plot/swmmoutrunlayer_codes.cpp
        src/plot/mesh2drunlayer.cpp
        src/plot/gwnetworkexchangesource.cpp
        src/results/gwledgermodel.cpp
        src/results/sigmacolumnmodel.cpp
        src/plot/groundwatersectionstyle.cpp
        src/plot/groundwatersectionpainter.cpp
        src/plot/meshattributesource.cpp
        src/results/runspeciescatalog.cpp
        src/results/meshregionaggregate.cpp
        src/results/resulttable.cpp
        src/plot/pollutantload.cpp
        src/plot/reportseries.cpp
        src/plot/observedcsvrunlayer.cpp

        # Layers
        src/layers/openswmmvislayer.cpp
        src/layers/tilepyramidlayer.cpp
        src/layers/gisvectorlayer.cpp
        src/layers/timeserieslayer.cpp
        src/ui/panels/timeserieslayerbrowser.cpp
        src/timeseries/timeseriesstore.cpp
        src/plot/timeseriesrunlayer.cpp
        src/timeseries/timeseriesassignment.cpp
        src/ui/dialogs/timeseriesassignmentdialog.cpp
        src/ui/dialogs/comparisonplot_timeseries.cpp
        src/feature/featuregeometry.cpp
        src/feature/featuretypes.cpp
        src/feature/featureroles.cpp
        src/feature/footprints.cpp
        src/feature/featurestore.cpp
        src/layers/featurelayer.cpp
        src/map/featurecommands.cpp
        src/map/tools/maptoolfeaturedraw.cpp
        src/map/tools/maptoolfeatureedit.cpp
        src/ui/dialogs/newfeaturelayerdialog.cpp
        src/ui/dialogs/featurefieldeditor.cpp
        src/ui/panels/featurelayerpanel.cpp
        src/ui/panels/featurefielddelegate.cpp
        src/layers/gisobjectref.cpp
        src/layers/gisrasterlayer.cpp
        src/layers/wcslayer.cpp
        src/layers/wmslayer.cpp
        src/layers/wmtslayer.cpp
        src/layers/wfslayer.cpp
        src/layers/swmmmodellayer.cpp
        src/ui/dialogs/inheritedpropertiesdialog.cpp
        include/ui/dialogs/inheritedpropertiesdialog.h
        src/ui/panels/dataobjectaggregateselection.cpp
        include/ui/panels/dataobjectaggregateselection.h
        src/layers/inheritedpropertyedits.cpp
        include/layers/inheritedpropertyedits.h
        src/layers/nodestructureedits.cpp
        include/layers/nodestructureedits.h
        src/layers/nodecoupling2d.cpp
        src/layers/hydrographmodels.cpp
        src/layers/speciesattributes.cpp
        src/layers/vjsourcesummary.cpp
        src/layers/gwsourcesummary.cpp
        src/layers/swmmresultslayer.cpp
        src/layers/tabulardatalayer.cpp
        src/layers/unavailablelayer.cpp
        src/layers/xyztilelayer.cpp
        src/layers/annotationtextitem.cpp
        src/layers/annotationfeatures.cpp
        src/layers/annotationlayer.cpp
        src/layers/modellabelslayer.cpp
        src/layers/modelbackdroplayer.cpp

        # Map / GIS
        src/map/spatialreferencesystem.cpp
        src/map/mapextent.cpp
        src/map/crsmanager.cpp
        src/map/mapcanvas.cpp
        src/map/mapsurfacenotifier.cpp
        src/map/maprenderjob.cpp
        src/map/channelmeshadoptioncommand.cpp
        src/map/mapundostack.cpp
        # Object-creation defaults applied by the Add*Commands (see
        # workplans/OBJECT_CREATION_DEFAULTS_PLAN_2026-08-03.md).
        src/map/objectdefaultsapplier.cpp
        # FEATURE_LAYER_TO_SWMM_IMPORT — import-specific undo commands.
        src/map/importcommands.cpp

        # 3D scene (workplans/3D_GLOBE_VIEWER_PLAN_2026-12-05.md)
        src/scene/geoframe.cpp
        src/scene/scenecameramodel.cpp
        src/scene/tilepyramid.cpp
        src/scene/scenenavigationcontroller.cpp
        src/scene/globerenderer.cpp
        src/scene/networksnapshot.cpp
        src/scene/extrusionsnapshot.cpp
        src/scene/catchmentsnapshot.cpp
        src/scene/meshsnapshot.cpp
        src/scene/particlesnapshot.cpp
        src/scene/meshpick.cpp
        src/scene/meshpass.cpp
        src/scene/meshlocator.cpp
        src/scene/extrusionpass.cpp
        src/scene/meshoverlaypass.cpp
        src/scene/particlepass.cpp
        src/scene/surchargepass.cpp
        src/scene/waterpass.cpp
        src/scene/networkpass.cpp
        src/scene/globesceneitem.cpp
        src/scene/basemaptilesource.cpp
        src/scene/drapelayers.cpp
        src/scene/globeview.cpp
        src/scene/heightfield.cpp
        src/scene/meshbed.cpp
        src/scene/meshlabels.cpp
        src/scene/terraindisplaymodel.cpp
        src/scene/terraintilesource.cpp
        src/scene/onlineterrainraster.cpp
        src/scene/losslesswebp.cpp
        src/scene/sceneoverlaywidget.cpp
        src/scene/modelmarker.cpp
        src/scene/sceneviewactions.cpp
        # Undoable per-cell 2D mesh attribute edits (toolbar / panel / dialog).
        src/map/meshcommands.cpp
        # Slice BB Phase 8.6.16 — QUndoCommand for per-class renderer edits.
        src/map/legendclasseditcommands.cpp
        # Gap B1 — canonical legend-content helpers shared by both legend views.
        src/map/legendcontent.cpp
        src/map/legendstyleundorecorder.cpp
        src/map/openswmmvisgraphicsview.cpp
        src/map/openswmmvisscene.cpp
        src/map/graphicsitems.cpp
        src/map/scalebarsettings.cpp
        src/map/snapengine.cpp
        src/map/swmmlayeritem.cpp
        src/map/swmmlayerqsgrenderer.cpp
        src/map/swmm2dmeshqsgrenderer.cpp
        src/map/swmm2dresultsqsgrenderer.cpp
        src/map/profilepathoverlay.cpp
        src/map/selectionbeaconoverlay.cpp
        src/map/meshprofileoverlay.cpp

        # Map tools
        src/map/tools/maptool.cpp
        src/map/tools/maptoolprofilemarker.cpp
        src/map/tools/maptoolpan.cpp
        src/map/tools/maptoolzoom.cpp
        src/map/tools/maptoolmeasure.cpp
        src/map/tools/maptoolselect.cpp
        src/map/tools/maptoolselectpolygon.cpp
        src/map/tools/maptoolplotpick.cpp
        src/map/tools/maptooldrawbox.cpp
        src/map/tools/maptoolpicknode.cpp
        src/map/nodepicksession.cpp
        src/map/tools/maptoolpick2dcells.cpp
        src/map/tools/maptoolmeshprofile.cpp
        src/map/tools/maptoolparticlerelease.cpp
        src/map/tools/maptoolmeshselectvertex.cpp
        src/map/tools/maptoolmeshselectedge.cpp
        src/map/tools/maptoolidentify.cpp
        src/map/tools/maptooladdnode.cpp
        src/map/tools/maptooladdvirtualnode.cpp
        src/map/tools/conduitsplitpick.cpp
        src/map/tools/maptooladdinletnode.cpp
        src/map/tools/maptooladdlink.cpp
        src/map/tools/maptooladdgage.cpp
        src/map/tools/maptooladdsubcatchment.cpp
        src/map/tools/maptooladdtext.cpp
        src/map/tools/maptoolselectprofile.cpp

        # Project / workspace
        src/project/openswmmvisworkspace.cpp
        src/project/openswmmvisworkspacemodel.cpp
        src/project/openswmmvissession.cpp
        src/project/examplesseeder.cpp
        src/project/projectserializer.cpp
        src/project/saveaspathnormalizer.cpp
        src/project/swmmvisproject.cpp

        # Plugins (engine plugin SDK bridge)
        src/layers/swmm2dmeshlayer.cpp
        src/layers/swmm2dresultslayer.cpp
        src/layers/swmm2dflowstreaks.cpp
        src/layers/swmm2dregionalsurface.cpp
        src/layers/meshspatialgrid.cpp
        src/io/mesh2dh5reader.cpp
        src/io/mesh2dlivevariables.cpp
        src/io/mesh2dderivedvariables.cpp
        src/io/mesh2dresultvector.cpp
        src/io/lidstates.cpp
        src/io/mesh2dvariablegisexport.cpp
        src/ui/dialogs/resultvariableexportdialog.cpp
        src/render/resultscalargeometry.cpp
        src/io/mesh2dresultsexport.cpp
        src/io/rptparser.cpp
        src/io/timeseriesparse.cpp
        src/io/gdaldrivers.cpp
        src/io/rastergeoref.cpp
        src/io/vectorexport.cpp
        src/io/swmmexport.cpp
        src/io/meshexport.cpp

        # ── Curve (Slice BQ Phase 6.7.1) ─────────────────────────────────────
        src/curve/curveprovider.cpp
        src/curve/curveregistry.cpp
        src/curve/curveundocommands.cpp

        # ── Pattern (Slice BQ Phase 6.7.2) ───────────────────────────────────
        src/pattern/patternprovider.cpp
        src/pattern/patternregistry.cpp
        src/pattern/patternundocommands.cpp

        # ── Controls (Slice BR Phase 6.8.1/2) ────────────────────────────────
        src/controls/controlruleprovider.cpp
        src/controls/controlruleregistry.cpp
        src/controls/ruleheader.cpp
        src/controls/rulesyntaxhighlighter.cpp
        src/controls/rulevalidator.cpp
        src/ui/models/rulelistmodel.cpp
        src/ui/widgets/commandpalette.cpp
        src/ui/widgets/commandpalettelauncher.cpp
        src/ui/widgets/commandpalettemodel.cpp
        src/ui/widgets/shortcuteditorwidget.cpp
        src/ui/widgets/rulecodeeditor.cpp
        src/ui/dialogs/ruleseditordialog.cpp
        # Iteration 4 — treatment-expression editing stack (highlighter +
        # completing editor + cell delegate; NodeCompoundEditDialog Treatment).
        src/ui/widgets/treatmentexpressionedit.cpp
        src/ui/widgets/gwfexpressionedit.cpp

        # ── Climatology ([TEMPERATURE]/[EVAPORATION]/[ADJUSTMENTS]) ───────────
        src/ui/dialogs/climatologydialog.cpp
        src/ui/dialogs/heatconfigdialog.cpp
        src/ui/dialogs/initialbedqualitydialog.cpp
        src/ui/configurationsession.cpp
        src/ui/dialogs/heatrasterassigndialog.cpp
        src/assignment/heatassignment.cpp
        src/ui/dialogs/wateragesourcesdialog.cpp
        src/ui/dialogs/initialqualitydialog.cpp
        src/ui/dialogs/reactionsystemeditordialog.cpp
        src/ui/widgets/reactionexpressionedit.cpp

        # ── Transect (Slice BQ Phase 6.7.4) ──────────────────────────────────
        src/transect/transectprovider.cpp
        src/transect/transectregistry.cpp
        src/transect/transectundocommands.cpp
        src/ui/models/transectlistmodel.cpp
        src/ui/models/transectstationtablemodel.cpp
        src/ui/widgets/transectchartview.cpp
        src/ui/dialogs/transectpropertybag.cpp
        src/ui/dialogs/transecteditordialog.cpp

        # ── Section geometry editor (issue #15) ─────────────────────────────
        src/sectiongeometry/sectiongeometryprovider.cpp
        src/sectiongeometry/sectiongeometryregistry.cpp
        src/sectiongeometry/sectiongeometryundocommands.cpp
        src/sectiongeometry/sectionconversion.cpp
        src/sectiongeometry/sectionboundaryio.cpp
        src/sectiongeometry/sectionboundarygis.cpp
        src/ui/models/sectionvertextablemodel.cpp
        src/ui/sectionview/sectiongeometrysnap.cpp
        src/ui/sectionview/sectiongeometrycanvas.cpp
        src/ui/sectionview/sectiondepthscrubber.cpp
        src/ui/sectionview/sectionstatusstrip.cpp
        src/ui/widgets/sectionpropertieschartview.cpp
        src/ui/sectionview/sectiongeometryeditor.cpp
        src/ui/sectionview/sectiongisimportdialog.cpp
        src/ui/sectionview/parametricsection.cpp
        src/ui/sectionview/xsectdimensionhandles.cpp
        src/ui/sectionview/sectionpoints.cpp
        src/ui/sectionview/transectpoints.cpp
        src/ui/sectionview/shapepoints.cpp
        src/ui/sectionview/streetsection.cpp

        # ── Street ([STREETS] parametric cross-sections) ─────────────────────
        src/street/streetprovider.cpp
        src/street/streetregistry.cpp
        src/ui/models/streetlistmodel.cpp
        src/ui/dialogs/streeteditordialog.cpp

        # ── Pollutant ([POLLUTANTS]) ─────────────────────────────────────────
        src/pollutant/pollutantprovider.cpp
        src/pollutant/pollutantregistry.cpp
        src/ui/models/pollutantlistmodel.cpp
        src/ui/dialogs/pollutanteditordialog.cpp

        # ── Land use ([LANDUSES]) ────────────────────────────────────────────
        src/landuse/landuseprovider.cpp
        src/landuse/landuseregistry.cpp
        src/ui/models/landuselistmodel.cpp
        src/ui/models/qualityfunctiontablemodels.cpp
        src/ui/dialogs/landuseeditordialog.cpp

        # ── Aquifer ([AQUIFERS]) ─────────────────────────────────────────────
        src/aquifer/aquiferprovider.cpp
        src/aquifer/aquiferregistry.cpp
        src/ui/models/aquiferlistmodel.cpp
        src/ui/dialogs/aquifereditordialog.cpp

        # ── Snowpack ([SNOWPACKS]) ───────────────────────────────────────────
        src/snowpack/snowpackprovider.cpp
        src/snowpack/snowpackregistry.cpp
        src/ui/models/snowpacklistmodel.cpp
        src/ui/dialogs/snowpackeditordialog.cpp

        # ── Inlet ([INLETS]) ─────────────────────────────────────────────────
        src/inlet/inletprovider.cpp
        src/inlet/inletregistry.cpp
        src/inlet/inletundocommands.cpp
        src/ui/models/inletlistmodel.cpp
        src/ui/models/meshrecipemodel.cpp
        src/ui/dialogs/inletpropertybag.cpp
        src/ui/dialogs/inleteditordialog.cpp
        src/ui/widgets/inletdrawingview.cpp

        # ── LID control ([LID_CONTROLS]) ─────────────────────────────────────
        src/lid/lidcontrolprovider.cpp
        src/lid/lidcontrolregistry.cpp
        src/ui/models/lidnodelayermodel.cpp
        src/ui/models/lidcontrollistmodel.cpp
        src/ui/dialogs/lidcontroleditordialog.cpp
        # AQUIFER_GROUNDWATER_EXCHANGE G4 — groundwater exchange editor
        src/ui/dialogs/groundwaterexchangedialog.cpp
        src/ui/properties/groundwatersummary.cpp
        src/ui/properties/propertyrows.cpp

        # ── User flags ([USER_FLAGS] / [USER_FLAG_VALUES]) ───────────────────
        src/ui/models/userflagsmodel.cpp
        src/ui/models/maptoolsmodel.cpp
        src/ui/dialogs/userflagsdialog.cpp
        src/ui/dialogs/userflagvaluesdialog.cpp
        src/ui/properties/userflagseditref.cpp
        src/ui/properties/userflagseditbutton.cpp
        src/ui/properties/initialqualityeditref.cpp
        src/ui/properties/initialqualityeditbutton.cpp

        # ── Timeseries (Slice BQ Phase 6.7.3) ────────────────────────────────
        src/timeseries/timeseriesprovider.cpp
        src/timeseries/timeseriesregistry.cpp
        src/timeseries/timeseriesseriescommands.cpp
        src/timeseries/timeseriesundocommands.cpp
        src/mesh/burnedrasterwriter.cpp
        src/mesh/meshcavity.cpp
        src/mesh/channelburnexport.cpp
        src/mesh/channelburnmesh.cpp
        src/mesh/meshedgebcremap.cpp
        src/mesh/channelburn.cpp
        src/mesh/channelburnboundary.cpp
        src/mesh/channelburnlattice.cpp
        src/mesh/channelburnnetwork.cpp
        src/mesh/channelburnprofile.cpp
        src/mesh/channelburnselector.cpp
        src/mesh/dtmsampler.cpp
        src/mesh/meshautocouple.cpp
        src/mesh/meshboundarygraph.cpp
        src/mesh/meshenginesync.cpp
        src/mesh/corridorsource.cpp
        src/mesh/meshstagecache.cpp
        src/mesh/dtmraster.cpp
        src/mesh/boundaryconditioning.cpp
        src/mesh/terrainsizefield.cpp
        src/mesh/terrainerrorfield.cpp
        src/mesh/meshhierarchicalrefinement.cpp
        src/mesh/terrainlocalcopy.cpp
        src/mesh/terrainbreaklines.cpp
        src/mesh/meshhoverprobe.cpp
        src/mesh/meshnodemapper.cpp
        src/mesh/meshgwpreview.cpp
        src/mesh/meshobjectref.cpp
        src/plugins/filefilterregistry.cpp

        # Output (Slice QA)
        src/output/outputstatsregistry.cpp
        src/layers/traceanalysislayer.cpp
        src/layers/particletracelayer.cpp
        src/output/particletracecontroller.cpp
        src/ui/dialogs/traceanalysisdialog.cpp
        src/output/tracecontroller.cpp
        src/output/tracedata.cpp
        src/output/tracesnapshot.cpp
        src/output/traceanalysisstore.cpp
        src/output/particletracerun.cpp
        src/output/particletracefile.cpp
        src/output/particletracereport.cpp
        src/output/particletracejob.cpp

        # Simulation
        src/simulation/runpathresolver.cpp
        src/simulation/simulationrunner.cpp
        src/results/summarytables.cpp
        include/results/summarytables.h
        src/simulation/componentexecution.cpp
        include/simulation/componentexecution.h
        src/ui/dialogs/componentexecutiondialog.cpp
        include/ui/dialogs/componentexecutiondialog.h
        src/simulation/composerlaunch.cpp
        include/simulation/composerlaunch.h
        src/ui/dialogs/composeropendialog.cpp
        include/ui/dialogs/composeropendialog.h
        src/simulation/modelcheck.cpp
        include/simulation/modelcheck.h
        src/ui/dialogs/modelcheckdialog.cpp
        src/ui/dialogs/commitrevisiondialog.cpp
        src/ui/dialogs/milestonedialog.cpp
        src/ui/dialogs/morerunresultsdialog.cpp
        src/simulation/runresultgroups.cpp
        src/ui/dialogs/switchscenariodialog.cpp
        src/ui/dialogs/newscenariodialog.cpp
        src/ui/dialogs/applypatchdialog.cpp
        src/ui/dialogs/exportpatchdialog.cpp
        src/ui/dialogs/updatescenariosdialog.cpp
        src/ui/dialogs/cleanuphistorydialog.cpp
        src/ui/dialogs/exportprojectdialog.cpp
        src/ui/dialogs/combineintodialog.cpp
        src/ui/widgets/patchpreviewview.cpp
        include/ui/dialogs/modelcheckdialog.h
        include/ui/dialogs/commitrevisiondialog.h
        include/ui/dialogs/milestonedialog.h
        include/ui/dialogs/morerunresultsdialog.h
        include/simulation/runresultgroups.h
        include/ui/dialogs/switchscenariodialog.h
        include/ui/dialogs/newscenariodialog.h
        include/ui/dialogs/applypatchdialog.h
        include/ui/dialogs/exportpatchdialog.h
        include/ui/dialogs/updatescenariosdialog.h
        include/ui/dialogs/cleanuphistorydialog.h
        include/ui/dialogs/exportprojectdialog.h
        include/ui/dialogs/combineintodialog.h
        include/ui/widgets/patchpreviewview.h
        src/project/modelsnapshot.cpp
        include/project/modelsnapshot.h
        src/simulation/hotstartdocument.cpp
        include/simulation/hotstartdocument.h
        src/ui/dialogs/hotstartinspectordialog.cpp
        include/ui/dialogs/hotstartinspectordialog.h
        src/simulation/checkpointmodel.cpp
        src/ui/dialogs/checkpointsdialog.cpp
        src/simulation/checkpointworker.cpp
        src/simulation/simulationstatusmodel.cpp

        # UI utilities
        src/ui/util/externalcolumnfile.cpp
        src/ui/util/figurecapture.cpp
        src/ui/util/tableclipboard.cpp

        # UI panels
        src/ui/panels/attributedelegates.cpp
        src/ui/panels/propertiespanel.cpp
        src/ui/panels/particletracedock.cpp
        src/ui/panels/particletracepanel.cpp
        src/ui/panels/sectionviewpanel.cpp
        src/ui/panels/groundwaterchemistrypage.cpp
        src/ui/panels/groundwaterfeaturespage.cpp
        src/ui/panels/groundwaterpanelwidgets.cpp
        src/ui/panels/groundwaterpanel.cpp
        src/ui/sectionview/aquifercolumnview.cpp

        # ── Section view (Slice SP) ──────────────────────────────────────────
        src/ui/sectionview/xsectsampler.cpp
        src/ui/sectionview/sectiondiagram.cpp
        src/ui/sectionview/sectionpreviewwidget.cpp
        src/ui/sectionview/sectionmodelbuilders.cpp
        src/ui/sectionview/lidlayerdiagram.cpp
        src/ui/sectionview/aquiferdiagram.cpp
        src/ui/sectionview/culverticonrenderer.cpp
        src/ui/dialogs/culvertcodedialog.cpp
        src/ui/sectionview/xsecticonrenderer.cpp
        src/ui/panels/attributetablepanel.cpp
        src/ui/panels/layertreepanel.cpp
        src/ui/panels/layertreecategories.cpp
        src/ui/panels/layertreetargets.cpp
        src/ui/panels/objectbrowserpanel.cpp
        src/ui/panels/overviewmappanel.cpp
        src/ui/panels/featureaggregateselection.cpp
        src/ui/properties/datarecordsref.cpp
        src/ui/panels/dataobjectattributetablemodel.cpp
        src/ui/panels/meshattributetablemodel.cpp
        src/ui/panels/meshaggregateselection.cpp
        src/ui/panels/swmmaggregateselection.cpp
        include/ui/panels/swmmaggregateselection.h
        src/ui/panels/nodecompoundtablemodel.cpp
        include/ui/panels/nodecompoundtablemodel.h
        src/ui/panels/subcatchqualitytablemodel.cpp
        include/ui/panels/subcatchqualitytablemodel.h
        src/ui/panels/usagetablemodel.cpp
        include/ui/panels/usagetablemodel.h
        include/ui/properties/usageeditref.h
        include/ui/properties/usageeditbutton.h
        src/ui/properties/usageeditbutton.cpp
        src/ui/panels/groundwaterexchangetablemodel.cpp
        include/ui/panels/groundwaterexchangetablemodel.h
        src/ui/panels/swmmattributetablemodel.cpp
        src/ui/panels/swmmobjecttreemodel.cpp
        src/ui/panels/curvepointtablemodel.cpp
        src/ui/panels/patternfactortablemodel.cpp
        src/ui/panels/tabulardatatablemodel.cpp
        src/ui/panels/timeserieslistmodel.cpp
        src/ui/panels/timeseriestablemodel.cpp
        # Slice BB Phase 8.6.11 / 8.6.16 — dockable per-class legend / style editor.
        src/ui/panels/plotpanelview.cpp
        src/ui/panels/plotdock.cpp
        src/ui/panels/legenddock.cpp
        src/ui/panels/scenariospanel.cpp
        src/ui/panels/scenariochangespanel.cpp
        src/ui/panels/controlactionspanel.cpp
        src/ui/panels/changedetailspanel.cpp
        src/ui/panels/scenariocomparebar.cpp
        src/ui/panels/follownotice.cpp
        src/ui/panels/sidebysideview.cpp
        src/map/scenariochangesoverlay.cpp
        src/ui/panels/resultdeltasbar.cpp
        src/map/resultdeltasoverlay.cpp
        src/map/controlactionlabel.cpp
        # Slice Z.18 — always-open layer-styling editor dock.
        src/ui/panels/layerstylingdock.cpp
        # I2 — an imagery layer's Symbology: where it is draped in 3D.
        src/ui/panels/imagerysymbologypanel.cpp

        # UI models (Slice BB Phase 8.6.16 — legend layer tree).
        src/ui/models/legendlayertreemodel.cpp
        src/ui/models/legenditemtreemodel.cpp

        # UI delegates (Slice BB Phase 8.6.16 — legend swatch click-to-edit).
        src/ui/delegates/datetimedelegate.cpp
        src/ui/delegates/legendcolordelegate.cpp
        src/ui/delegates/numberformatpropertydelegate.cpp

        # UI property adapters
        src/ui/properties/swmmlinkpropertyadapter.cpp
        src/ui/properties/swmmnodepropertyadapter.cpp
        src/ui/properties/swmmsubcatchpropertyadapter.cpp
        src/ui/properties/meshvertexpropertyadapter.cpp      # §V.VF
        src/ui/properties/meshedgepropertyadapter.cpp        # §V.VF
        src/ui/properties/meshtrianglepropertyadapter.cpp    # §V.VF

        # Compound editor cell widget (Slice DB.2)
        src/ui/properties/nodecompoundeditref.cpp
        src/ui/properties/nodecompoundeditbutton.cpp
        # Phase 3 — subcatchment compound editor (land use / GW / LID)
        src/ui/properties/subcatchcompoundeditref.cpp
        src/ui/properties/subcatchcompoundeditbutton.cpp

        # Link compound editor cell widget (Slice SC.1)
        src/ui/properties/linkcompoundeditref.cpp
        src/ui/properties/linkcompoundeditbutton.cpp

        # Culvert code cell (ATTRIBUTE_EDITOR_WIRING Phase 0; the chooser)
        src/ui/properties/culvertcodes.cpp
        src/ui/properties/culvertcoderef.cpp
        src/ui/properties/culvertconduit.cpp
        src/ui/properties/culvertcodeeditbutton.cpp
        src/ui/properties/linkendpointcombobox.cpp

        # Rain gage recording-interval H:MM combo (DA.2 parity)
        src/ui/properties/rainintervalref.cpp
        src/ui/properties/rainintervalcombobox.cpp

        # Data-object picker cell widget (Slice DA.4.3)
        src/ui/properties/dataobjectref.cpp
        src/ui/properties/dataobjectpickereditor.cpp

        # Non-spatial Data Object adapters (Slice DA.2)
        src/ui/properties/swmmdataobjectpropertyadapter.cpp
        src/ui/properties/swmmaquiferpropertyadapter.cpp
        src/ui/properties/swmmcontrolrulepropertyadapter.cpp
        src/ui/properties/swmmcurvepropertyadapter.cpp
        src/ui/properties/swmmhydrographpropertyadapter.cpp
        src/ui/properties/swmminletpropertyadapter.cpp
        src/ui/properties/swmmlandusepropertyadapter.cpp
        src/ui/properties/swmmlidcontrolpropertyadapter.cpp
        src/ui/properties/swmmpatternpropertyadapter.cpp
        src/ui/properties/swmmpollutantpropertyadapter.cpp
        src/ui/properties/swmmraingagepropertyadapter.cpp
        src/ui/properties/swmmsnowpackpropertyadapter.cpp
        src/ui/properties/swmmstreetpropertyadapter.cpp
        src/ui/properties/swmmtimeseriespropertyadapter.cpp
        src/ui/properties/swmmtransectpropertyadapter.cpp

        # Property editor framework (Slice BM)
        src/ui/properties/propertyeditorregistry.cpp

        # UI editors (Slice BM.0-Browse-Edit)
        src/ui/editors/comprehensiveeditorregistry.cpp
        src/ui/editors/dataobjectdraftsession.cpp

        # Dialogs
        # Shared confirm → convert → summary flow for node/link type changes.
        src/ui/dialogs/typeconversionflow.cpp
        src/ui/dialogs/typeconversionmenu.cpp
        src/ui/dialogs/crsselectiondialog.cpp
        src/ui/dialogs/crschangedialog.cpp
        src/ui/dialogs/aboutdialog.cpp
        src/ui/dialogs/mesh2daquifermodel.cpp
        src/ui/dialogs/meshsnowdialog.cpp
        src/ui/models/meshsnowmodel.cpp
        src/ui/dialogs/mesh2dgroundwaterdialog.cpp
        src/ui/dialogs/mesh2dgwsourcemodel.cpp
        src/ui/dialogs/mesh2dsectionroweditor.cpp
        src/ui/dialogs/frozengroundrowmodel.cpp
        src/ui/dialogs/frozengrounddialog.cpp
        src/ui/dialogs/mesh2dsectionrowmodel.cpp
        src/ui/dialogs/mesh2dsurfacequalitydialog.cpp
        src/ui/dialogs/mesh2dboundaryqualitymodel.cpp
        src/ui/dialogs/assignraingagesdialog.cpp
        src/ui/dialogs/meshattributeassigndialog.cpp
        src/ui/dialogs/selectbylocationdialog.cpp
        src/ui/dialogs/infilassigntoselectiondialog.cpp
        src/ui/dialogs/meshgenerationdialog.cpp
        src/ui/dialogs/remap1d2ddialog.cpp
        src/ui/dialogs/roofdeliverydialog.cpp
        src/ui/dialogs/rooffootprintsdialog.cpp
        src/ui/dialogs/channelburndialog.cpp
        src/ui/dialogs/nodecompoundeditdialog.cpp
        src/ui/dialogs/subcatchcompoundeditdialog.cpp
        src/ui/dialogs/linkcompoundeditdialog.cpp
        src/ui/dialogs/inletjunctionsetupdialog.cpp
        src/ui/dialogs/hydrographgroupeditor.cpp
        src/ui/dialogs/newprojectdialog.cpp
        src/ui/dialogs/aiproviderspage.cpp
        src/ui/dialogs/installedextensionspage.cpp
        src/ui/dialogs/pluginsdialog.cpp
        src/ui/dialogs/registryconsentdialog.cpp
        src/ui/dialogs/registryinstalldialog.cpp
        src/ui/dialogs/preferencesdialog.cpp
        # Object Defaults preferences page (self-contained widget).
        src/ui/dialogs/objectdefaultspage.cpp
        src/ui/dialogs/simulationoptionsdialog.cpp
        src/ui/dialogs/simulationoptionshelpers.cpp
        src/ui/dialogs/simoptions/enginecapabilities.cpp
        src/ui/dialogs/simoptions/simoptionscontext.cpp
        src/ui/dialogs/simoptions/simoptionspage.cpp
        src/ui/dialogs/simoptions/datespage.cpp
        src/ui/dialogs/simoptions/filespage.cpp
        src/ui/dialogs/simoptions/hydraulicspage.cpp
        src/ui/dialogs/simoptions/meshpage.cpp
        src/ui/dialogs/simoptions/modelspage.cpp
        src/ui/dialogs/simoptions/computebackendmodel.cpp
        src/ui/dialogs/simoptions/performancepage.cpp
        src/ui/dialogs/simoptions/qualitypage.cpp
        src/ui/dialogs/simoptions/ardtransportmodels.cpp
        src/ui/dialogs/simoptions/rainfall2dtags.cpp
        src/ui/dialogs/simoptions/spatialpage.cpp
        src/ui/dialogs/simoptions/titlenotespage.cpp
        src/ui/dialogs/simoptions/twodpage.cpp
        src/ui/dialogs/hotstartsavesmodel.cpp
        src/ui/dialogs/pathbrowsedelegate.cpp
        src/ui/dialogs/pluginstablemodel.cpp
        src/ui/dialogs/processcomponentsmodel.cpp
        src/ui/dialogs/comparisonplotdialog.cpp
        src/ui/dialogs/rainfallvisualizationdialog.cpp
        src/ui/dialogs/comparisonpairsdialog.cpp
        src/ui/dialogs/plotvariablepickerdialog.cpp
        src/ui/dialogs/chartpropertiesdialog.cpp
        # Slice BB Phase 8.6.16 — legend right-click "Properties…" dialog.
        src/ui/dialogs/legendpropertiesdialog.cpp
        # Slice U-2 / U-3 — unified LayerStyleDialog + ILayerStyleSubject impl.
        src/ui/dialogs/ilayerstylesubject.cpp
        src/ui/dialogs/istyleeditorwidget.cpp
        src/ui/dialogs/irendererpanel.cpp
        src/ui/dialogs/symbologytab.cpp
        src/ui/dialogs/labelstab.cpp
        # VS.5/VS.11 — Temporal/Mask/AuxStorage/Joins/Diagrams tab widgets removed.
        src/ui/dialogs/stylemanagerdialog.cpp
        src/ui/dialogs/kindtreesymbologypanel.cpp
        src/ui/dialogs/layerstyledialog.cpp
        src/ui/dialogs/sublayerselectiondialog.cpp
        # FEATURE_LAYER_TO_SWMM_IMPORT — feature layer → SWMM objects import.
        src/ui/dialogs/import/importtargetregistry.cpp
        src/ui/dialogs/import/importmapping.cpp
        src/ui/dialogs/import/importplanning.cpp
        src/ui/dialogs/import/importdefaults.cpp
        src/ui/dialogs/import/featurelayerimporter.cpp
        src/ui/dialogs/import/importmappingmodel.cpp
        src/ui/dialogs/import/importpreviewmodel.cpp
        src/ui/dialogs/import/importfeaturelayerdialog.cpp
        # Slice Z.2 — Rule-as-ILayerStyleSubject adapter impl.
        src/ui/dialogs/rulestylesubject.cpp
        # Slice Z.3 — Rule-driven Symbology tab widget impl.
        src/ui/dialogs/rulesymbologytab.cpp
        # Slice U-V — custom GIS-themed editor widgets.
        src/ui/dialogs/editors/featurestyleeditor.cpp
        # SE.1–SE.3 — dedicated editors for the *SymbolStyleAdapter family.
        src/ui/dialogs/editors/symbolstyleeditors.cpp
        # O2-1 — 2D results layer-level display panel.
        src/ui/dialogs/swmm2dresultsstylepanel.cpp
        src/ui/dialogs/swmm2dmeshstylepanel.cpp
        src/ui/dialogs/particletracestylepanel.cpp
        src/ui/dialogs/particletracereportdialog.cpp
        src/ui/dialogs/rastersymbologypanel.cpp
        # SE.4 — dedicated editors for the raster / mesh / 2D archetypes.
        src/ui/dialogs/editors/symbolstyleeditors2d.cpp
        src/ui/dialogs/editors/swmmelementsymboleditor.cpp
        src/ui/dialogs/editors/gisvectorsymboleditor.cpp
        src/ui/dialogs/editors/kindrendererpanel.cpp
        src/ui/dialogs/editors/flowarroweditor.cpp
        src/ui/dialogs/editors/sizechanneleditor.cpp
        # Slice US.1 — classification bindings impl (UNIFIED_STYLING plan S1).
        src/ui/dialogs/editors/classificationbindings.cpp
        src/ui/widgets/sunpositionthumb.cpp
        src/ui/dialogs/editors/singlesymbolrendererpanel.cpp
        src/ui/dialogs/editors/markershapeeditor.cpp
        src/ui/dialogs/editors/graduatedrendererpanel.cpp
        src/ui/dialogs/editors/basesymbolgroup.cpp
        src/ui/dialogs/editors/categorizedrendererpanel.cpp
        src/ui/dialogs/editors/rulebasedrendererpanel.cpp
        # Slice IO-10 — relative-path picker + portability normalizer.
        src/ui/widgets/relativepathpicker.cpp
        src/project/ioportabilitynormalizer.cpp

        src/ui/widgets/colorbutton.cpp
        src/ui/widgets/labelconfigeditor.cpp
        src/ui/dialogs/labelexpressiondialog.cpp
        src/ui/widgets/dashstylecombo.cpp
        src/ui/widgets/markershapecombo.cpp
        src/ui/widgets/stylepreviewswatch.cpp
        src/ui/dialogs/dialoglayoutpersistence.cpp
        src/ui/dialogs/dialoglayoutwatcher.cpp
        src/ui/dialogs/dialogregistry.cpp
        src/ui/dialogs/curveeditordialog.cpp
        src/ui/dialogs/patterneditordialog.cpp
        src/ui/dialogs/timeserieseditordialog.cpp
        src/ui/dialogs/colorrampeditordialog.cpp
        src/ui/dialogs/mesh2dresultsexportdialog.cpp
        src/ui/dialogs/exportlayerdialog.cpp
        src/ui/dialogs/statisticsdashboarddialog.cpp
        src/ui/dialogs/statusreportdialog.cpp
        src/ui/dialogs/tabularresultsdialog.cpp
        src/ui/dialogs/scatterplotdialog.cpp
        src/ui/dialogs/customreportdialog.cpp
        src/ui/dialogs/textlayersdialog.cpp
        src/ui/dialogs/annotationstyledialog.cpp
        src/ui/dialogs/calibrationdatadialog.cpp
        src/ui/dialogs/profilepathpickerdialog.cpp
        src/ui/dialogs/profileplotdialog.cpp
        src/ui/dialogs/profileoptionsdialog.cpp
        src/ui/dialogs/meshprofileplotdialog.cpp
        src/ui/dialogs/rasterprofileplotdialog.cpp
        src/ui/dialogs/profilesourcestyleadapter.cpp
        src/ui/dialogs/wmsconnectiondialog.cpp
        src/ui/dialogs/wmtsconnectiondialog.cpp
        src/ui/dialogs/addbasemapdialog.cpp
        src/ui/dialogs/licenseagreementdialog.cpp

        # Toolbars
        src/ui/actionregistry.cpp
        src/ui/mdiworkspacechrome.cpp
        src/ui/theme/thememanager.cpp
        src/ui/theme/chromestyle.cpp
        src/ui/theme/tooltipformatter.cpp
        src/ui/theme/iconfactory.cpp
        src/ui/toolbars/compacttoolbarcontroller.cpp
        src/ui/toolbars/mesheditingtoolbar.cpp
        src/ui/toolbars/ribboncompactor.cpp
        src/ui/toolbars/ribbongroup.cpp
        src/ui/toolbars/ribbonsplitbutton.cpp
        src/ui/toolbars/terraintoolbar.cpp
        src/ui/toolbars/viewtoolbar.cpp

        # Widgets
        src/ui/widgets/basemaphttpheaderswidget.cpp
        src/ui/widgets/profilelayerpanel.cpp
        src/ui/widgets/seriesstyleeditor.cpp
        src/ui/widgets/perattributethemingwidget.cpp
        src/ui/widgets/legendoverlay.cpp
        src/ui/widgets/maplegendcard.cpp
        src/ui/widgets/maptoolsoverlay.cpp
        src/ui/widgets/overlaychrome.cpp
        src/ui/widgets/viewcontrolsoverlay.cpp
        src/ui/widgets/onlineterrainprompt.cpp
        src/ui/dialogs/onlineterrainrasterdialog.cpp
        src/ui/widgets/planlockchip.cpp
        src/ui/widgets/groundwaterdisplaypopup.cpp
        src/ui/widgets/scalarpickerpopup.cpp
        src/ui/widgets/terrainpopover.cpp
        src/ui/widgets/sunpopover.cpp
        src/ui/widgets/viewreadout.cpp
        src/ui/widgets/playbackstrip.cpp
        src/ui/widgets/timeoverlay.cpp
        src/ui/widgets/interactivechartview.cpp
        src/ui/accessibility/chartaccessible.cpp
        src/ui/widgets/cursorwindowslider.cpp
        src/ui/widgets/chartaxisformatcontroller.cpp
        src/ui/widgets/timeserieseditchartview.cpp
        src/ui/widgets/curveeditchartview.cpp
        src/ui/widgets/patterneditchartview.cpp
        src/ui/widgets/attributepickermenu.cpp
        src/ui/widgets/rangeslider.cpp
        src/ui/widgets/statssummarypanel.cpp
        src/ui/widgets/labeledcontrols.cpp
        # Slice BB-α — color-ramp combobox impl.
        src/ui/widgets/colorrampcombobox.cpp
        # Slice US.1 — shared classification editor impl (UNIFIED_STYLING plan S1).
        src/ui/widgets/classificationeditor.cpp
        src/ui/widgets/colorcelldelegate.cpp
        # Cell-data styling (2026-12-03) — category class table for the mesh cell fill.
        src/ui/widgets/meshcategoryclasseditor.cpp
        # Slice D1-a — ClassificationScheme cell editor + style-grid delegate impl.
        src/ui/widgets/classificationschemecelleditor.cpp
        src/ui/widgets/stylepropertydelegate.cpp
        # Phase GG0d — mesh generation region-defaults table impl.
        src/ui/widgets/meshregiondefaultswidget.cpp
        src/ui/widgets/meshrunlogwidget.cpp
        src/ui/widgets/meshconstraintsourceswidget.cpp
        src/ui/widgets/meshconstraintpreviewwidget.cpp
        src/ui/widgets/meshresolutionwidget.cpp
        src/ui/widgets/nodecouplingselector.cpp
        src/ui/widgets/corridorsourceswidget.cpp
        src/ui/widgets/welcomepage.cpp

        # ── Forms ────────────────────────────────────────────────────────────
        forms/swmmvis.ui

        # ── Translation ──────────────────────────────────────────────────────
        ${TS_FILES}

        # ── Resources ────────────────────────────────────────────────────────
        ${app_icon_macos}
        ${app_icon_resource_windows}
)

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(SWMMVis
        MANUAL_FINALIZATION
        ${PROJECT_SOURCES}
        resources/swmmvis.qrc
        resources/about.qrc
        resources/basemap/world_basemap.qrc
    )
    # QSG-2D-1M Phase 8 — compile the scalar-fill material shaders to .qsb
    # (resource paths :/resources/shaders/scalarfill.{vert,frag}.qsb).
    qt_add_shaders(SWMMVis "swmmvis_scalarfill_shaders"
        BATCHABLE
        PREFIX "/"
        FILES
            resources/shaders/scalarfill.vert
            resources/shaders/scalarfill.frag
            resources/shaders/scalarband.vert
            resources/shaders/scalarband.frag
            resources/shaders/flowparticle.vert
            resources/shaders/flowparticle.frag
            resources/shaders/mapmask.frag
    )
    # 3D globe viewer P2.3 — the globe's tile and sky shaders (:/scene/shaders/*.qsb). Texture
    # arrays and gl_VertexIndex need GLSL 330 / ES 300.
    qt_add_shaders(SWMMVis "swmmvis_globe_shaders"
        GLSL "300es,330"
        PREFIX "/scene"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/src/scene"
        FILES
            src/scene/shaders/globe_tile.vert
            src/scene/shaders/globe_tile.frag
            src/scene/shaders/globe_tile_decal.vert
            src/scene/shaders/globe_tile_decal.frag
            src/scene/shaders/globe_sky.vert
            src/scene/shaders/globe_sky.frag
            src/scene/shaders/network_line.vert
            src/scene/shaders/network_line.frag
            src/scene/shaders/network_marker.vert
            src/scene/shaders/network_marker.frag
            src/scene/shaders/network_arrow.vert
            src/scene/shaders/network_arrow.frag
            src/scene/shaders/network_solid.vert
            src/scene/shaders/network_solid.frag
            src/scene/shaders/network_prism.vert
            src/scene/shaders/network_prism.frag
            src/scene/shaders/network_layer.vert
            src/scene/shaders/network_layer.frag
            src/scene/shaders/mesh_cells.vert
            src/scene/shaders/mesh_cells.frag
            src/scene/shaders/mesh_cells_decal.frag
            src/scene/shaders/mesh_locate.vert
            src/scene/shaders/mesh_locate.frag
            src/scene/shaders/mesh_bed.vert
            src/scene/shaders/mesh_bed_far.vert
            src/scene/shaders/mesh_bed.frag
            src/scene/shaders/mesh_field.frag
            src/scene/shaders/depth_copy.vert
            src/scene/shaders/depth_copy.frag
            src/scene/shaders/mesh_water.vert
            src/scene/shaders/mesh_water.frag
            src/scene/shaders/mesh_gwtable.vert
            src/scene/shaders/mesh_gwtable.frag
            src/scene/shaders/mesh_vertex.vert
            src/scene/shaders/mesh_arrow.vert
            src/scene/shaders/mesh_arrow.frag
            src/scene/shaders/mesh_streak.vert
            src/scene/shaders/mesh_streak.frag
            src/scene/shaders/particle_cells.vert
            src/scene/shaders/particle_cells.frag
            src/scene/shaders/surcharge_cone.vert
            src/scene/shaders/surcharge_cone.frag
            src/scene/shaders/network_fill.vert
            src/scene/shaders/network_fill.frag
            src/scene/shaders/extrusion.vert
            src/scene/shaders/extrusion.frag
    )
    # 4K quads fps (2026-12-15): the 2D mesh locator's ground variant, mesh_locate.frag without
    # its bed mode (MeshPass draws it whenever the mesh is on the ground).
    qt_add_shaders(SWMMVis "swmmvis_globe_ground_shader"
        GLSL "300es,330"
        PREFIX "/scene"
        DEFINES LOCATE_GROUND=1
        FILES src/scene/shaders/mesh_locate.frag
        OUTPUTS shaders/mesh_locate_ground.frag.qsb)
    # Bed fix B-F (2026-12-15): the 2D mesh at its bed paints its near leaves from their own
    # triangles: mesh_bed.vert and mesh_locate.frag in their forward variant.
    qt_add_shaders(SWMMVis "swmmvis_globe_forward_shaders"
        GLSL "300es,330"
        PREFIX "/scene"
        DEFINES LOCATE_FORWARD=1
        FILES
            src/scene/shaders/mesh_bed.vert
            src/scene/shaders/mesh_locate.frag
        OUTPUTS
            shaders/mesh_bed_forward.vert.qsb
            shaders/mesh_locate_forward.frag.qsb)
    # Lever B (2026-12-16): the 2D mesh at its bed paints its near leaves from a visibility
    # buffer: mesh_bed.vert/.frag write each triangle's id, mesh_locate.frag shades from it.
    qt_add_shaders(SWMMVis "swmmvis_globe_visibility_shaders"
        GLSL "300es,330"
        PREFIX "/scene"
        DEFINES LOCATE_VISIBILITY=1
        FILES
            src/scene/shaders/mesh_bed.vert
            src/scene/shaders/mesh_bed.frag
            src/scene/shaders/mesh_locate.frag
        OUTPUTS
            shaders/mesh_bed_visible.vert.qsb
            shaders/mesh_bed_visible.frag.qsb
            shaders/mesh_locate_visible.frag.qsb)
    # Compile translation/*.ts and embed the .qm files under :/i18n, where main.cpp's loader
    # looks; also gives translators the SWMMVis_lupdate / update_translations targets.
    qt_add_translations(SWMMVis
        SOURCE_TARGETS SWMMVis
        TS_FILES ${TS_FILES}
        RESOURCE_PREFIX "/i18n")
else()
    if(ANDROID)
        add_library(SWMMVis SHARED ${PROJECT_SOURCES})
    else()
        add_executable(SWMMVis ${PROJECT_SOURCES})
    endif()
    qt5_add_translation(QM_FILES ${TS_FILES})
endif()

target_include_directories(SWMMVis
    PRIVATE include
    PRIVATE forms
    PRIVATE ${GDAL_INCLUDE_DIRS}
    # legacy_version.h (LEGACY_SWMM_VERSION macros used by swmmvis.cpp) is
    # provided transitively by the prebuilt engine: the installed package puts
    # the generated header on OpenSWMMEngine::openswmm_engine's INSTALL_INTERFACE
    # include path (include/openswmm/legacy/engine), so linking the engine is
    # sufficient — no reference to the engine's internal build targets.
)

find_package(HDF5 REQUIRED COMPONENTS C)
target_include_directories(SWMMVis PRIVATE ${HDF5_INCLUDE_DIRS})

# Connections to AI providers (Preferences → AI providers).
include(cmake/AiProviders.cmake)

target_link_libraries(SWMMVis
    PRIVATE
        meshkit::runtime meshkit::core_qt meshkit::io_qt
        openswmmvis_extensions
        openswmmvis_ai
        swmmvis_build_info
        Qt${QT_VERSION_MAJOR}::Widgets
        Qt${QT_VERSION_MAJOR}::OpenGL
        Qt${QT_VERSION_MAJOR}::OpenGLWidgets
        Qt${QT_VERSION_MAJOR}::Network
        Qt${QT_VERSION_MAJOR}::Concurrent
        Qt${QT_VERSION_MAJOR}::Svg
        Qt${QT_VERSION_MAJOR}::Charts
        Qt${QT_VERSION_MAJOR}::Qml
        Qt${QT_VERSION_MAJOR}::Quick
        Qt${QT_VERSION_MAJOR}::QuickWidgets
        Qt${QT_VERSION_MAJOR}::PrintSupport
        Qt6::GuiPrivate
        GDAL::GDAL
        HydroCoupleOgc::HydroCoupleOgc
        OpenSSL::SSL
        OpenSSL::Crypto
        nanoflann::nanoflann
        $<$<TARGET_EXISTS:QPropertyModel>:QPropertyModel>
        openswmm_engine
        predicates_lib
        ${HDF5_C_LIBRARIES}
)

# SE.0 — define HAVE_QPROPERTYMODEL whenever the QPropertyModel target is
# available (it's linked just above under the same guard). This compiles in
# the QPropertyModel-backed property-grid fallback in SingleSymbolPanel
# (singlesymbolrendererpanel.cpp), which surfaces every *SymbolStyleAdapter's
# grouped Q_PROPERTYs — including the marker-shape combo — so the Single
# Symbol editor is never an empty "no editor registered" panel.
target_compile_definitions(SWMMVis
    PRIVATE
        $<$<TARGET_EXISTS:QPropertyModel>:HAVE_QPROPERTYMODEL>
)

# ── macOS native window helper ──────────────────────────────────────────────
# On macOS, floating dialogs are attached as NSWindow child windows of the main
# window (see attachAsChildWindow) so they stay above the app's own windows
# without floating above OTHER applications. Objective-C++ + AppKit.
if(APPLE)
    target_sources(SWMMVis PRIVATE src/platform/macoswindowutils.mm)
    target_link_libraries(SWMMVis PRIVATE "-framework AppKit")
endif()
# Review A-21 — the system's increase-contrast and reduce-motion settings (NSWorkspace on macOS,
# SystemParametersInfo on Windows), read by ThemeManager.
if(APPLE)
    target_sources(SWMMVis PRIVATE src/platform/systemaccessibility.mm)
else()
    target_sources(SWMMVis PRIVATE src/platform/systemaccessibility.cpp)
endif()

set_target_properties(SWMMVis PROPERTIES
    QT_QML_MODULE_NO_IMPORT_SCAN TRUE
    MACOSX_BUNDLE_GUI_IDENTIFIER org.openswmm.swmmvis
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    MACOSX_BUNDLE_COPYRIGHT "Copyright (C) 2026 Caleb Buahin. Licensed under GPLv3."
    MACOSX_BUNDLE TRUE
    WIN32_EXECUTABLE TRUE
)

# ── Windows stack reserve ───────────────────────────────────────────────────
# Windows threads default to a 1 MiB stack RESERVE taken from the PE header,
# and Qt passes dwStackSize = 0 to CreateThread, so QtConcurrent workers get
# that same 1 MiB — versus 8 MiB for the macOS main thread. The mesh pipeline
# runs on a pool worker; the generator's loops are iterative, but reserving
# 8 MiB keeps the headroom the pipeline is routinely exercised against on
# macOS. It is address space, not committed memory.
if(MSVC)
    target_link_options(SWMMVis PRIVATE /STACK:8388608)
elseif(MINGW)
    target_link_options(SWMMVis PRIVATE -Wl,--stack,8388608)
endif()

# 64-bit only. On a 32-bit Windows build the 2 GiB user address space makes
# every large-mesh pool allocation fail, and nothing else in this file pins the
# architecture — CMakePresets uses Ninja and inherits whatever cl.exe is on
# PATH, so an x86 Native Tools prompt would silently produce one.
if(WIN32 AND NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR
        "SWMMVis requires a 64-bit Windows build (found ${CMAKE_SIZEOF_VOID_P}-byte "
        "pointers). Configure from an x64 Native Tools prompt.")
endif()

# ── Portable GDAL / PROJ data (vcpkg) ───────────────────────────────────────
# Copy the vcpkg-installed share trees into the SWMMVis output so
# setupBundledGisDataPaths() can find them without a system install.
#   - macOS .app bundle: SWMMVis.app/Contents/Resources/{gdal,proj}/
#   - Linux / Windows  : <exe-dir>/{gdal,proj}/
#
# Severity when the data cannot be staged: fatal on Windows, where there is no
# system PROJ to fall back on, so a missing proj.db means the shipped installer
# has no CRS support at all. Elsewhere a system-installed PROJ usually covers
# it, so a non-vcpkg configure stays buildable and only warns.
if(WIN32)
    set(_SWMMVIS_GIS_DATA_SEVERITY FATAL_ERROR)
else()
    set(_SWMMVIS_GIS_DATA_SEVERITY WARNING)
endif()
if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
    set(_SWMMVIS_GDAL_SHARE "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/gdal")
    set(_SWMMVIS_PROJ_SHARE "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/proj")
    if(EXISTS "${_SWMMVIS_GDAL_SHARE}" AND EXISTS "${_SWMMVIS_PROJ_SHARE}")
        if(APPLE)
            # POST_BUILD: place data in Contents/Resources/; macdeployqt preserves them.
            set(_SWMMVIS_GDAL_DEST "$<TARGET_BUNDLE_CONTENT_DIR:SWMMVis>/Resources/gdal")
            set(_SWMMVIS_PROJ_DEST "$<TARGET_BUNDLE_CONTENT_DIR:SWMMVis>/Resources/proj")
            add_custom_command(TARGET SWMMVis POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_directory
                    "${_SWMMVIS_GDAL_SHARE}" "${_SWMMVIS_GDAL_DEST}"
                COMMAND ${CMAKE_COMMAND} -E copy_directory
                    "${_SWMMVIS_PROJ_SHARE}" "${_SWMMVIS_PROJ_DEST}"
                COMMENT "Copy GDAL/PROJ share data into .app bundle Resources (portable)"
                VERBATIM
            )
            # install(): the whole bundle (incl. Resources) is installed via install(BUNDLE)
            # in the deployment block below — no extra rule needed here for macOS.
        else()
            set(_SWMMVIS_GDAL_DEST "$<TARGET_FILE_DIR:SWMMVis>/gdal")
            set(_SWMMVIS_PROJ_DEST "$<TARGET_FILE_DIR:SWMMVis>/proj")
            add_custom_command(TARGET SWMMVis POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_directory
                    "${_SWMMVIS_GDAL_SHARE}" "${_SWMMVIS_GDAL_DEST}"
                COMMAND ${CMAKE_COMMAND} -E copy_directory
                    "${_SWMMVIS_PROJ_SHARE}" "${_SWMMVIS_PROJ_DEST}"
                COMMENT "Copy GDAL/PROJ share data alongside SWMMVis (portable)"
                VERBATIM
            )
            # install(): mirror the same share data into the install tree so
            # CPack picks them up. Place beside the executable (BINDIR).
            # Trailing slash on the source is REQUIRED: without it,
            # install(DIRECTORY) copies the directory ITSELF into DESTINATION,
            # yielding bin/gdal/gdal + bin/proj/proj — one level deeper than
            # setupBundledGisDataPaths() probes (<exedir>/gdal, <exedir>/proj),
            # so the packaged app finds no proj.db and CRS operations fail.
            # With the slash the CONTENTS are copied, matching the POST_BUILD
            # copy_directory layout the build tree uses.
            install(DIRECTORY "${_SWMMVIS_GDAL_SHARE}/"
                DESTINATION ${CMAKE_INSTALL_BINDIR}/gdal
                COMPONENT Runtime
            )
            install(DIRECTORY "${_SWMMVIS_PROJ_SHARE}/"
                DESTINATION ${CMAKE_INSTALL_BINDIR}/proj
                COMPONENT Runtime
            )
        endif()
    else()
        # Without proj.db the CRS pickers enumerate zero systems and every
        # reprojection fails — but nothing else breaks, so this must not be
        # allowed to pass silently through configure/build/package.
        message(${_SWMMVIS_GIS_DATA_SEVERITY}
            "GDAL/PROJ share data not found in the vcpkg tree:\n"
            "  ${_SWMMVIS_GDAL_SHARE}\n"
            "  ${_SWMMVIS_PROJ_SHARE}\n"
            "Both must exist to deploy a portable proj.db. Without them the "
            "packaged application cannot select or transform coordinate "
            "reference systems.")
    endif()
else()
    message(${_SWMMVIS_GIS_DATA_SEVERITY}
        "VCPKG_INSTALLED_DIR / VCPKG_TARGET_TRIPLET are not defined, so the "
        "GDAL and PROJ data directories cannot be located. Configure with the "
        "vcpkg toolchain (use a CMakePresets preset); otherwise the build "
        "produces an application with no bundled proj.db and no CRS support.")
endif()

# ── Bundled example projects (Welcome page) ─────────────────────────────────
# Two kinds of example land in the examples dir the launcher scans
# (ExamplesSeeder::discoverExamples — src/project/examplesseeder.cpp):
#   - flat top-level .inp files (legacy single-file examples), and
#   - one SUBDIRECTORY per full example project (.inp + .oswp or .gpkg + data
#     sidecars + optional example.json manifest for display name/description).
# The seeder mirrors this payload into the per-user app-data dir at startup,
# and the Welcome page always copies an example elsewhere before opening it.
set(_SWMMVIS_EXAMPLE_INPS
    "${CMAKE_CURRENT_SOURCE_DIR}/examples/demo_road_culvert/road_culvert.inp"
    "${CMAKE_CURRENT_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
)
set(_SWMMVIS_EXAMPLE_DIRS
    "${CMAKE_CURRENT_SOURCE_DIR}/examples/bellinge_2d"
    "${CMAKE_CURRENT_SOURCE_DIR}/examples/channel_burn_boundary"
    "${CMAKE_CURRENT_SOURCE_DIR}/examples/rubinato2017"
    # Built by scripts/build_history_example.py.
    "${CMAKE_CURRENT_SOURCE_DIR}/examples/site_drainage_scenarios"
)
# Curated SWASHES analytical-verification cases (example.json groups them
# under their own Welcome-page category). Decks are regenerated from the QA
# suite by scripts/import_swashes_examples.py — input files only.
foreach(_swashes_case IN ITEMS
        swashes_bump_shock
        swashes_bump_subcritical
        swashes_bump_transcritical
        swashes_lake_at_rest_immersed
        swashes_macdonald_rain_sub
        swashes_macdonald_short_sub2sup
        swashes_p2d_jump_short
        swashes_ritter_dry_dam_break
        swashes_stoker_wet_dam_break
        swashes_thacker_radial_2d)
    list(APPEND _SWMMVIS_EXAMPLE_DIRS
         "${CMAKE_CURRENT_SOURCE_DIR}/examples/${_swashes_case}")
endforeach()
if(APPLE)
    # POST_BUILD into Contents/Resources/examples; install(TARGETS ... BUNDLE) ships it,
    # same as the GDAL/PROJ Resources above. Wipe the dest first so the dir reflects
    # exactly the curated list (no stale files from a previously-bundled example linger).
    set(_SWMMVIS_EXAMPLES_DEST "$<TARGET_BUNDLE_CONTENT_DIR:SWMMVis>/Resources/examples")
    set(_SWMMVIS_EXAMPLE_DIR_CMDS "")
    foreach(_ex_dir IN LISTS _SWMMVIS_EXAMPLE_DIRS)
        get_filename_component(_ex_name "${_ex_dir}" NAME)
        list(APPEND _SWMMVIS_EXAMPLE_DIR_CMDS
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                    "${_ex_dir}" "${_SWMMVIS_EXAMPLES_DEST}/${_ex_name}")
    endforeach()
    add_custom_command(TARGET SWMMVis POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${_SWMMVIS_EXAMPLES_DEST}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_SWMMVIS_EXAMPLES_DEST}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${_SWMMVIS_EXAMPLE_INPS} "${_SWMMVIS_EXAMPLES_DEST}/"
        ${_SWMMVIS_EXAMPLE_DIR_CMDS}
        COMMENT "Copy bundled examples into SWMMVis.app/Contents/Resources/examples"
        VERBATIM
    )
else()
    # Linux + Windows: install into the share tree CPack packages.
    # CMAKE_INSTALL_DATAROOTDIR = "share" on all platforms, matching search path #1.
    install(FILES ${_SWMMVIS_EXAMPLE_INPS}
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/openswmmgui/examples
        COMPONENT Runtime
    )
    # No trailing slash — the directory itself is copied under examples/.
    install(DIRECTORY ${_SWMMVIS_EXAMPLE_DIRS}
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/openswmmgui/examples
        COMPONENT Runtime
    )
endif()

# ── Qt and GDAL runtime deployment ─────────────────────────────────────────
# POST_BUILD: makes the build-tree binary runnable without system-installed deps.
# INSTALL:    cmake --install creates a self-contained staging tree for CPack.
#
# macOS  : macdeployqt bundles Qt frameworks + all linked dylibs (GDAL and all
#          transitive deps) into the .app bundle. Runs at POST_BUILD and again
#          at install time on the freshly-installed bundle.
# Windows: windeployqt copies Qt DLLs (POST_BUILD + install); the entire vcpkg
#          bin/ is copied for GDAL and every transitive DLL; the prebuilt
#          openswmm_engine.dll (imported package) is copied explicitly.
# Linux  : vcpkg lib/*.so* are copied next to the executable via a cmake -P
#          helper that follows symlink chains; the prebuilt openswmm_engine.so
#          (imported package) is copied explicitly; RPATH is set to $ORIGIN.
#
# On EVERY platform the engine's runtime-loaded GPU surface-solver plugin
# (openswmm_gpu_omp) is co-located with the engine library: it is dlopen()ed by
# the engine (SurfaceSolverFactory), never link-time, so no deploy tool sees it.
# Placing it beside the engine lib lets the factory's dladdr/GetModuleHandleEx
# search root find it and `auto`-select the OpenMP backend on large meshes.

if(OPENSWMM_DATA_TARGETS)
    # Keep the modules in the loader's application-relative search directory.
    # A generated translation unit makes a Data-only rebuild re-run application
    # deployment/signing on every generator, including Visual Studio and Xcode.
    set(_data_stamp "${CMAKE_CURRENT_BINARY_DIR}/bundled-data/$<CONFIG>/plugin-revision.cpp")
    add_custom_command(OUTPUT "${_data_stamp}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory
                "${CMAKE_CURRENT_BINARY_DIR}/bundled-data/$<CONFIG>"
        COMMAND "${CMAKE_COMMAND}" -E touch "${_data_stamp}"
        DEPENDS ${OPENSWMM_DATA_TARGETS}
        COMMENT "Refresh bundled Data plugin deployment"
        VERBATIM)
    target_sources(SWMMVis PRIVATE "${_data_stamp}")
    add_dependencies(SWMMVis ${OPENSWMM_DATA_TARGETS})
    list(TRANSFORM OPENSWMM_DATA_TARGETS REPLACE "(.+)" "$<TARGET_FILE:\\1>" OUTPUT_VARIABLE _data_files)
    add_custom_command(TARGET SWMMVis POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:SWMMVis>/plugins/gui"
        # The single module these three replace, left by an earlier build.
        COMMAND "${CMAKE_COMMAND}" -E rm -f
                "$<TARGET_FILE_DIR:SWMMVis>/plugins/gui/${CMAKE_SHARED_MODULE_PREFIX}openswmm_data${CMAKE_SHARED_MODULE_SUFFIX}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${_data_files}
                "$<TARGET_FILE_DIR:SWMMVis>/plugins/gui"
        COMMENT "Bundle Data Sources in the GUI extension search directory"
        VERBATIM)
    if(APPLE)
        set(_data_license_dir "$<TARGET_BUNDLE_CONTENT_DIR:SWMMVis>/Resources/licenses/openswmm.gui.data")
    else()
        set(_data_license_dir "$<TARGET_FILE_DIR:SWMMVis>/licenses/openswmm.gui.data")
        install(TARGETS ${OPENSWMM_DATA_TARGETS}
            LIBRARY DESTINATION "${CMAKE_INSTALL_BINDIR}/plugins/gui" COMPONENT Runtime
            RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}/plugins/gui" COMPONENT Runtime)
        if(UNIX)
            # Build dependencies live beside the executable; installed libraries
            # live under lib/ (or the configured GNUInstallDirs equivalent).
            set_target_properties(${OPENSWMM_DATA_TARGETS} PROPERTIES
                BUILD_WITH_INSTALL_RPATH TRUE
                INSTALL_RPATH "$ORIGIN/../..;$ORIGIN/../../../${CMAKE_INSTALL_LIBDIR}")
        endif()
        install(FILES "${openswmmdata_SOURCE_DIR}/LICENSE" "${openswmmdata_SOURCE_DIR}/NOTICE"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/openswmm.gui.data" COMPONENT Runtime)
        install(DIRECTORY "${openswmmdata_SOURCE_DIR}/LICENSES/"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/openswmm.gui.data/LICENSES" COMPONENT Runtime)
    endif()
    add_custom_command(TARGET SWMMVis POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_data_license_dir}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${openswmmdata_SOURCE_DIR}/LICENSE" "${openswmmdata_SOURCE_DIR}/NOTICE" "${_data_license_dir}"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${openswmmdata_SOURCE_DIR}/LICENSES"
                "${_data_license_dir}/LICENSES"
        VERBATIM)
else()
    # Reconfiguring an existing build with bundling disabled must not ship a
    # stale module copied by the previous enabled build.
    foreach(_part "" _terrain _usgs _noaa)
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E rm -f
                    "$<TARGET_FILE_DIR:SWMMVis>/plugins/gui/${CMAKE_SHARED_MODULE_PREFIX}openswmm_data${_part}${CMAKE_SHARED_MODULE_SUFFIX}"
            VERBATIM)
    endforeach()
    if(APPLE)
        set(_data_license_dir "$<TARGET_BUNDLE_CONTENT_DIR:SWMMVis>/Resources/licenses/openswmm.gui.data")
    else()
        set(_data_license_dir "$<TARGET_FILE_DIR:SWMMVis>/licenses/openswmm.gui.data")
    endif()
    add_custom_command(TARGET SWMMVis POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_data_license_dir}"
        VERBATIM)
endif()

# The macOS app is packaged from its bundle, so the licenses of QtKeychain, MeshKit and
# HydroCoupleOgc go inside it. The other packages get them from install rules.
if(APPLE)
    add_custom_command(TARGET SWMMVis POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory
                "$<TARGET_BUNDLE_CONTENT_DIR:SWMMVis>/Resources/licenses/QtKeychain"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_PROPERTY:qt6keychain,BINARY_DIR>/LICENSE.txt"
                "$<TARGET_BUNDLE_CONTENT_DIR:SWMMVis>/Resources/licenses/QtKeychain/LICENSE.txt"
        COMMAND "${CMAKE_COMMAND}" -E make_directory
                "$<TARGET_BUNDLE_CONTENT_DIR:SWMMVis>/Resources/licenses/MeshKit"
                "$<TARGET_BUNDLE_CONTENT_DIR:SWMMVis>/Resources/licenses/HydroCoupleOgc"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${meshkit_SOURCE_DIR}/LICENSE" "${meshkit_SOURCE_DIR}/NOTICE"
                "${meshkit_SOURCE_DIR}/RELICENSING.md"
                "$<TARGET_BUNDLE_CONTENT_DIR:SWMMVis>/Resources/licenses/MeshKit"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${meshkit_SOURCE_DIR}/vendor/predicates/LICENSE"
                "$<TARGET_BUNDLE_CONTENT_DIR:SWMMVis>/Resources/licenses/MeshKit/predicates.txt"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${hydrocoupleogc_SOURCE_DIR}/LICENSE"
                "$<TARGET_BUNDLE_CONTENT_DIR:SWMMVis>/Resources/licenses/HydroCoupleOgc"
        VERBATIM)
endif()

# SWMMVis Automation (cmake/FetchSwmmvisAutomation.cmake): the plugin module goes
# beside the Data plugin, and its Python runtime (swmmvis_python/, which the
# plugin builds beside the module) beside it. macOS is the exception: there the
# runtime goes to Contents/Resources, because in Contents/MacOS codesign --deep
# takes its dotted folders (python3.13, tk9.0) for bundles and refuses to sign.
# The plugin looks for it there (RuntimeLayout::forPlugin). The runtime is copied
# with cp -R off Windows: cmake -E copy_directory follows symbolic links, which
# would duplicate libpython on Linux. The runtime's licenses/ (the plugin's LICENSE
# and NOTICE, every component's license texts, THIRD_PARTY_NOTICES.txt) also goes
# to licenses/openswmm.gui.python, beside the Data plugin's.
set(_automation_module "${CMAKE_SHARED_MODULE_PREFIX}swmmvis_python${CMAKE_SHARED_MODULE_SUFFIX}")
if(APPLE)
    set(_automation_runtime_dir "$<TARGET_BUNDLE_CONTENT_DIR:SWMMVis>/Resources/swmmvis_python")
    set(_automation_license_dir "$<TARGET_BUNDLE_CONTENT_DIR:SWMMVis>/Resources/licenses/openswmm.gui.python")
else()
    set(_automation_runtime_dir "$<TARGET_FILE_DIR:SWMMVis>/plugins/gui/swmmvis_python")
    set(_automation_license_dir "$<TARGET_FILE_DIR:SWMMVis>/licenses/openswmm.gui.python")
endif()
if(TARGET swmmvis_python)
    # As for the Data plugin, a rebuilt plugin runs deployment and signing again.
    # The plugin relinks when its runtime is staged again.
    set(_automation_stamp "${CMAKE_CURRENT_BINARY_DIR}/bundled-automation/$<CONFIG>/plugin-revision.cpp")
    add_custom_command(OUTPUT "${_automation_stamp}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory
                "${CMAKE_CURRENT_BINARY_DIR}/bundled-automation/$<CONFIG>"
        COMMAND "${CMAKE_COMMAND}" -E touch "${_automation_stamp}"
        DEPENDS swmmvis_python
        COMMENT "Refresh bundled SWMMVis Automation deployment"
        VERBATIM)
    target_sources(SWMMVis PRIVATE "${_automation_stamp}")
    add_dependencies(SWMMVis swmmvis_python)
    set(_automation_runtime "$<TARGET_FILE_DIR:swmmvis_python>/swmmvis_python")
    if(WIN32)
        set(_automation_copy "${CMAKE_COMMAND}" -E copy_directory "${_automation_runtime}"
            "${_automation_runtime_dir}")
    else()
        set(_automation_copy cp -R "${_automation_runtime}" "${_automation_runtime_dir}")
    endif()
    add_custom_command(TARGET SWMMVis POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:SWMMVis>/plugins/gui"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:swmmvis_python>"
                "$<TARGET_FILE_DIR:SWMMVis>/plugins/gui/$<TARGET_FILE_NAME:swmmvis_python>"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_automation_runtime_dir}"
        COMMAND ${_automation_copy}
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_automation_license_dir}"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${_automation_runtime}/licenses"
                "${_automation_license_dir}"
        COMMENT "Bundle SWMMVis Automation and its Python runtime"
        VERBATIM)
    if(NOT APPLE)
        install(TARGETS swmmvis_python
            LIBRARY DESTINATION "${CMAKE_INSTALL_BINDIR}/plugins/gui" COMPONENT Runtime
            RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}/plugins/gui" COMPONENT Runtime)
        install(DIRECTORY "${_automation_runtime}/"
            DESTINATION "${CMAKE_INSTALL_BINDIR}/plugins/gui/swmmvis_python"
            USE_SOURCE_PERMISSIONS COMPONENT Runtime)
        install(DIRECTORY "${_automation_runtime}/licenses/"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/openswmm.gui.python" COMPONENT Runtime)
        if(UNIX)
            set_target_properties(swmmvis_python PROPERTIES
                BUILD_WITH_INSTALL_RPATH TRUE
                INSTALL_RPATH "$ORIGIN/../..;$ORIGIN/../../../${CMAKE_INSTALL_LIBDIR}")
        endif()
    endif()
else()
    # Reconfiguring an existing build without the plugin must not ship the copy
    # an earlier build deployed.
    add_custom_command(TARGET SWMMVis POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E rm -f "$<TARGET_FILE_DIR:SWMMVis>/plugins/gui/${_automation_module}"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_automation_runtime_dir}"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_automation_license_dir}"
        VERBATIM)
endif()

# HydroCouple components of the engine package (an engine built with
# OPENSWMM_WITH_HYDROCOUPLE=ON), for HydroCouple Composer, which SWMMVis starts
# as a separate program. They ship as one folder that works by itself, with its
# own copy of the engine library (cmake/StageHydroCoupleComponents.cmake says
# why), outside every folder the application's own engine loads libraries from:
# Contents/Resources on macOS, the share tree on Windows and Linux.
# bundledComponentLibraryFolder() in src/simulation/componentexecution.cpp
# looks in both. On macOS the folder is filled and signed in the APPLE branch
# below, because the install copies the built bundle.
set(_swmmvis_hydrocouple_stage "${CMAKE_CURRENT_SOURCE_DIR}/cmake/StageHydroCoupleComponents.cmake")
if(IS_DIRECTORY "${OPENSWMMENGINE_INSTALL_DIR}/lib/hydrocouple/components")
    set(_swmmvis_hydrocouple TRUE)
    if(NOT APPLE)
        install(CODE
            "execute_process(COMMAND \"${CMAKE_COMMAND}\"
                \"-DENGINE_PREFIX=${OPENSWMMENGINE_INSTALL_DIR}\"
                \"-DDEST=\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_DATAROOTDIR}/hydrocouple/components\"
                -P \"${_swmmvis_hydrocouple_stage}\"
                COMMAND_ERROR_IS_FATAL ANY)"
            COMPONENT Runtime
        )
    endif()
else()
    set(_swmmvis_hydrocouple FALSE)
    message(STATUS "Engine package has no HydroCouple components; none are bundled")
endif()

if(APPLE)
    find_program(MACDEPLOYQT_EXECUTABLE macdeployqt
        HINTS "${Qt6_DIR}/../../../bin"
              "${QT_ROOT_DIR}/bin"
              "$ENV{QT_ROOT_DIR}/bin"
    )
    if(MACDEPLOYQT_EXECUTABLE)
        set(_data_mac_deploy_args "")
        set(_data_mac_install_arg "")
        foreach(_data_target IN LISTS OPENSWMM_DATA_TARGETS)
            list(APPEND _data_mac_deploy_args
                "-executable=$<TARGET_FILE_DIR:SWMMVis>/plugins/gui/$<TARGET_FILE_NAME:${_data_target}>")
            string(APPEND _data_mac_install_arg
                " \"-executable=\${CMAKE_INSTALL_PREFIX}/SWMMVis.app/Contents/MacOS/plugins/gui/$<TARGET_FILE_NAME:${_data_target}>\"")
        endforeach()
        if(TARGET swmmvis_python)
            list(APPEND _data_mac_deploy_args
                "-executable=$<TARGET_FILE_DIR:SWMMVis>/plugins/gui/$<TARGET_FILE_NAME:swmmvis_python>")
            string(APPEND _data_mac_install_arg
                " \"-executable=\${CMAKE_INSTALL_PREFIX}/SWMMVis.app/Contents/MacOS/plugins/gui/$<TARGET_FILE_NAME:swmmvis_python>\"")
        endif()
        # Capture a real dSYM BEFORE macdeployqt + codesign run, so the
        # debug-map links (N_OSO STABS) to per-.o DWARF are still intact.
        # macdeployqt re-links frameworks (@rpath rewrites) and codesign
        # re-stamps the executable; both can invalidate the embedded debug
        # map and prevent `atos` / `lldb image lookup` from resolving
        # SWMMVis frames to source.  Only emit the dSYM for Debug / RWDI
        # configs where users actually want backtraces — release builds
        # keep the existing fast path.
        find_program(DSYMUTIL_EXECUTABLE dsymutil)
        if(DSYMUTIL_EXECUTABLE)
            add_custom_command(TARGET SWMMVis POST_BUILD
                COMMAND "${DSYMUTIL_EXECUTABLE}"
                        "$<TARGET_FILE:SWMMVis>"
                        -o "$<TARGET_BUNDLE_DIR:SWMMVis>.dSYM"
                COMMENT "dsymutil: producing SWMMVis.app.dSYM for symbolicated backtraces"
                VERBATIM
            )
        endif()
        # -qmldir is REQUIRED, not optional. Unlike windeployqt — which sniffs
        # the QML marker out of the executable and deploys bin/qml unasked —
        # macdeployqt only scans for QML imports when pointed at a source dir,
        # and without it Contents/Resources/qml is never created. MapCanvas then
        # loads qrc:/openswmm/qml/swmmlayer.qml into its QQuickWidget, the
        # `import QtQuick` fails, setSource() leaves status != Ready,
        # rootObject() is null, and all three QSG renderers (mesh, 2D results,
        # 1D network) stay null. Because SWMMLayerItem::paint() skips the
        # element kinds QSG owns, the packaged app then draws no lines, points
        # or polygons at all — a silent, macOS-CI-only blank map. Dev builds hide
        # it: they resolve QtQuick through the Qt install's own import path.
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND "${MACDEPLOYQT_EXECUTABLE}"
                    "$<TARGET_BUNDLE_DIR:SWMMVis>"
                    "-qmldir=${CMAKE_CURRENT_SOURCE_DIR}/resources/qml"
                    ${_data_mac_deploy_args}
                    -always-overwrite
            COMMENT "macdeployqt: bundling Qt frameworks, QML modules and linked dylibs (incl. GDAL)"
            VERBATIM
        )
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND "${CMAKE_COMMAND}"
                    "-DAPP_BUNDLE=$<TARGET_BUNDLE_DIR:SWMMVis>"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/PruneUnsupportedQtSqlDrivers.cmake"
            VERBATIM
        )
    else()
        message(WARNING
            "macdeployqt not found — Qt frameworks will not be bundled. "
            "Set QT_ROOT_DIR or add the Qt bin directory to PATH.")
    endif()

    # Bundle the engine's runtime-loaded GPU surface-solver plugin (Kokkos
    # OpenMP, openswmm_gpu_omp). It is NOT a link-time dependency of SWMMVis —
    # the engine dlopen()s it at runtime — so macdeployqt does not see it and
    # never copies it. Place it next to the engine dylib in Contents/Frameworks
    # (where macdeployqt lands libopenswmm.engine.*.dylib) so the engine's
    # SurfaceSolverFactory, which resolves its search root via dladdr on the
    # loaded engine, discovers it and `auto` selects the OpenMP backend. libomp
    # is the plugin's only non-static, non-system dependency; co-locate it too
    # (the plugin's @loader_path RPATH then resolves it — and the engine itself
    # also needs it). The codesign step below re-signs the bundle including
    # these added dylibs. Source paths come from the prebuilt engine package
    # (OPENSWMMENGINE_INSTALL_DIR, set in cmake/FetchOpenSWMMEngine.cmake).
    set(_swmmvis_frameworks "$<TARGET_BUNDLE_DIR:SWMMVis>/Contents/Frameworks")
    if(EXISTS "${OPENSWMMENGINE_INSTALL_DIR}/bin/libomp.dylib")
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "${_swmmvis_frameworks}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${OPENSWMMENGINE_INSTALL_DIR}/bin/libomp.dylib" "${_swmmvis_frameworks}/"
            VERBATIM)
        # The engine's build leaves Homebrew's libomp folder as its FIRST
        # LC_RPATH. On a Mac with Homebrew's libomp the application loaded that
        # copy instead of the bundled one. Any module that resolves
        # @rpath/libomp.dylib through the bundle (SWMMVis Automation's openswmm
        # modules) then loaded the bundled copy beside it: two OpenMP runtimes in
        # one process. Delete the Homebrew rpaths, as for the GPU plugin below;
        # the engine's @loader_path rpath then finds the bundled libomp.
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND sh -c "for p in /opt/homebrew/opt/libomp/lib /usr/local/opt/libomp/lib; do install_name_tool -delete_rpath \"$p\" \"$0\" 2>/dev/null; done; true"
                    "${_swmmvis_frameworks}/libopenswmm.engine.6.dylib"
            VERBATIM)
    endif()
    if(EXISTS "${OPENSWMMENGINE_INSTALL_DIR}/lib/openswmm_metal_faces")
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/scripts/bundle_metal_worker.py"
                "${OPENSWMMENGINE_INSTALL_DIR}/lib/openswmm_metal_faces"
                "$<TARGET_BUNDLE_DIR:SWMMVis>"
            VERBATIM)
    endif()
    if(EXISTS "${OPENSWMMENGINE_INSTALL_DIR}/lib/libopenswmm_gpu_omp.dylib")
    add_custom_command(TARGET SWMMVis POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_swmmvis_frameworks}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${OPENSWMMENGINE_INSTALL_DIR}/lib/libopenswmm_gpu_omp.dylib"
                "${_swmmvis_frameworks}/"
        # The plugin depends on @rpath/libomp.dylib and carries Homebrew's
        # libomp directory as its FIRST LC_RPATH, so inside the bundle it
        # resolved Homebrew's copy while the engine resolved the bundled one:
        # TWO OpenMP runtimes (two spinning teams) in one process on any mesh
        # big enough to load the plugin. The previous `-change` of the
        # absolute path was a no-op — the dependency is already @rpath.
        # Delete the Homebrew rpaths instead; the plugin's @loader_path rpath
        # then finds the bundled libomp beside it. Idempotent: on a rebuild the
        # rpath is already gone and -delete_rpath's failure is ignored.
        COMMAND sh -c "for p in /opt/homebrew/opt/libomp/lib /usr/local/opt/libomp/lib; do install_name_tool -delete_rpath \"$p\" \"$0\" 2>/dev/null; done; true"
                "${_swmmvis_frameworks}/libopenswmm_gpu_omp.dylib"
        COMMENT "Bundle GPU plugin (openswmm_gpu_omp) + libomp into SWMMVis.app/Contents/Frameworks"
        VERBATIM
    )

    else()
        message(STATUS "Engine package has no GPU plugin; deploying the native CPU build")
    endif()

    # The engine's HydroCouple components (see the note above if(APPLE)). In
    # Contents/Resources, not Contents/Frameworks: there codesign keeps the
    # signatures of the folder's JSON files in extended attributes, which a
    # plain zip drops, and the application then fails verification.
    set(_swmmvis_hydrocouple_dest "$<TARGET_BUNDLE_CONTENT_DIR:SWMMVis>/Resources/hydrocouple/components")
    if(_swmmvis_hydrocouple)
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND "${CMAKE_COMMAND}" "-DENGINE_PREFIX=${OPENSWMMENGINE_INSTALL_DIR}"
                    "-DDEST=${_swmmvis_hydrocouple_dest}"
                    -P "${_swmmvis_hydrocouple_stage}"
            COMMENT "Bundle the engine's HydroCouple components into SWMMVis.app/Contents/Resources"
            VERBATIM)
    else()
        # Reconfiguring an existing build without them must not ship an earlier copy.
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E rm -rf "$<TARGET_BUNDLE_CONTENT_DIR:SWMMVis>/Resources/hydrocouple"
            VERBATIM)
    endif()

    # Ad-hoc re-sign after every build. Without this, when CMake
    # rebuilds a dependent dylib (engine, QPropertyModel, …) macOS's
    # dyld rejects the .app at launch with `EXC_BAD_ACCESS / SIGKILL
    # (Code Signature Invalid)` because the embedded code-directory
    # hash no longer matches the now-modified linked binary. The
    # `--deep --force` recurses into every nested .framework / .dylib
    # under Contents/. Empty signing identity (`-`) is the macOS
    # "ad-hoc" signature — fine for local development; release builds
    # should swap in a real Developer ID via -DCODESIGN_IDENTITY=…
    set(_codesign_identity "-")
    if(DEFINED CODESIGN_IDENTITY AND NOT "${CODESIGN_IDENTITY}" STREQUAL "")
        set(_codesign_identity "${CODESIGN_IDENTITY}")
    endif()
    # Bundle the legacy-engine worker executable (openswmm-legacy-worker). The
    # GUI launches it as a subprocess for isolated legacy (EPA-SWMM) runs — see
    # findLegacyWorker() in src/simulation/simulationrunner.cpp, which looks for
    # it beside the app executable first. It is NOT a link-time dependency of
    # SWMMVis, so no deploy tool copies it. Place it in Contents/MacOS next to
    # SWMMVis. The worker links the legacy engine dylib (which in turn needs
    # libomp) via @rpath; co-locate that dylib in Contents/Frameworks (where
    # libomp already lands above) and add a matching @loader_path/../Frameworks
    # rpath to the worker. copy (not copy_if_different) keeps the worker pristine
    # each build so the add_rpath never duplicates an existing entry. The .6
    # tracks the engine major version (SONAME libopenswmm.legacy.engine.6.dylib).
    # The worker is code-signed here and again by the deep bundle sign below.
    set(_swmmvis_macos "$<TARGET_BUNDLE_DIR:SWMMVis>/Contents/MacOS")
    set(_legacy_worker "${OPENSWMMENGINE_INSTALL_DIR}/bin/openswmm-legacy-worker")
    if(EXISTS "${_legacy_worker}")
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                    "${_legacy_worker}" "${_swmmvis_macos}/"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${OPENSWMMENGINE_INSTALL_DIR}/lib/libopenswmm.legacy.engine.6.dylib"
                    "${_swmmvis_frameworks}/"
            COMMAND install_name_tool -add_rpath "@loader_path/../Frameworks"
                    "${_swmmvis_macos}/openswmm-legacy-worker"
            COMMAND codesign --force --sign "${_codesign_identity}"
                    "${_swmmvis_macos}/openswmm-legacy-worker"
            COMMENT "Bundle legacy-engine worker + legacy dylib into SWMMVis.app"
            VERBATIM
        )
    else()
        message(WARNING
            "openswmm-legacy-worker not found at ${_legacy_worker} — the GUI's "
            "legacy (EPA-SWMM) engine option will fail to start a worker process.")
    endif()

    # Bundle the EPA SWMM 5.2.4 worker (openswmm-legacy-worker-5.2.4, built by
    # cmake/EngineVersions.cmake). Static solver → no engine dylib to copy; its
    # only non-system dependency is @rpath/libomp.dylib, already in
    # Contents/Frameworks above, reached through the added rpath once the
    # Homebrew rpaths are deleted (same idiom as the GPU plugin). The genex
    # in a POST_BUILD command adds no build dependency, hence add_dependencies.
    if(TARGET openswmm_legacy_worker_524)
        add_dependencies(SWMMVis openswmm_legacy_worker_524)
        set(_worker524 "${_swmmvis_macos}/$<TARGET_FILE_NAME:openswmm_legacy_worker_524>")
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                    "$<TARGET_FILE:openswmm_legacy_worker_524>" "${_swmmvis_macos}/"
            COMMAND install_name_tool -add_rpath "@loader_path/../Frameworks" "${_worker524}"
            COMMAND sh -c "for p in /opt/homebrew/opt/libomp/lib /usr/local/opt/libomp/lib; do install_name_tool -delete_rpath \"$p\" \"$0\" 2>/dev/null; done; true"
                    "${_worker524}"
            COMMAND codesign --force --sign "${_codesign_identity}" "${_worker524}"
            COMMENT "Bundle SWMM 5.2.4 legacy worker (static) into SWMMVis.app"
            VERBATIM
        )
    endif()

    # Refactored-engine command-line runner (openswmm). Shipped so the solver can
    # be driven without the GUI — batch runs, scripting, CI — from a single
    # install:
    #     /Applications/SWMMVis.app/Contents/MacOS/openswmm model.inp [rpt] [out]
    #
    # Contents/MacOS is where an auxiliary executable belongs in a bundle: it
    # stays inside the signed, notarizable unit and shares the dylibs already
    # deployed in Contents/Frameworks. The engine ships it with an
    # "@loader_path;@loader_path/../lib" rpath, neither of which resolves from
    # Contents/MacOS, so add the Frameworks path the same way the legacy worker
    # does. copy (not copy_if_different) keeps it pristine each build so
    # add_rpath cannot accumulate duplicate entries.
    set(_openswmm_cli "${OPENSWMMENGINE_INSTALL_DIR}/bin/openswmm")
    if(EXISTS "${_openswmm_cli}")
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                    "${_openswmm_cli}" "${_swmmvis_macos}/"
            COMMAND install_name_tool -add_rpath "@loader_path/../Frameworks"
                    "${_swmmvis_macos}/openswmm"
            COMMAND codesign --force --sign "${_codesign_identity}"
                    "${_swmmvis_macos}/openswmm"
            COMMENT "Bundle engine CLI (openswmm) into SWMMVis.app"
            VERBATIM
        )
    else()
        message(WARNING
            "openswmm CLI not found at ${_openswmm_cli} — the packaged app will "
            "not include a standalone command-line runner.")
    endif()

    # SWMMVis Automation's runtime is in Contents/Resources, which --deep seals
    # by hash without signing: sign its Mach-O files first.
    if(TARGET swmmvis_python)
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND "${CMAKE_COMMAND}" "-DFOLDER=${_automation_runtime_dir}"
                    "-DIDENTITY=${_codesign_identity}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/SignMachOFiles.cmake"
            VERBATIM)
    endif()
    # The HydroCouple components are in Contents/Resources too.
    if(_swmmvis_hydrocouple)
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND "${CMAKE_COMMAND}" "-DFOLDER=${_swmmvis_hydrocouple_dest}"
                    "-DIDENTITY=${_codesign_identity}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/SignMachOFiles.cmake"
            VERBATIM)
    endif()
    add_custom_command(TARGET SWMMVis POST_BUILD
        COMMAND codesign --force --sign "${_codesign_identity}" --deep
                "$<TARGET_BUNDLE_DIR:SWMMVis>"
        COMMAND codesign --verify --deep --strict "$<TARGET_BUNDLE_DIR:SWMMVis>"
        COMMENT "codesign: re-signing bundle (identity=${_codesign_identity})"
        VERBATIM
    )

    # POST_BUILD deployment has already rewritten this bundle's load commands.
    # Copy it as a directory so CMake does not replay its original RPATH edits
    # against the deployed executable (duplicate @executable_path entries and
    # attempts to delete build-tree paths that macdeployqt already removed).
    install(DIRECTORY "$<TARGET_BUNDLE_DIR:SWMMVis>"
        DESTINATION . USE_SOURCE_PERMISSIONS COMPONENT Runtime)

    # INSTALL: refresh Qt deployment on the installed bundle before re-signing.
    # -qmldir must be repeated here for the same reason it is needed above: this
    # is the bundle CPack turns into the shipped DMG, so if QML is missing HERE
    # the released app is the one with the blank map.
    if(MACDEPLOYQT_EXECUTABLE)
        install(CODE
            "execute_process(COMMAND
                \"${MACDEPLOYQT_EXECUTABLE}\"
                \"\${CMAKE_INSTALL_PREFIX}/SWMMVis.app\"
                \"-qmldir=${CMAKE_CURRENT_SOURCE_DIR}/resources/qml\"
                ${_data_mac_install_arg}
                -always-overwrite
                COMMAND_ERROR_IS_FATAL ANY)
             set(APP_BUNDLE \"\${CMAKE_INSTALL_PREFIX}/SWMMVis.app\")
             include(\"${CMAKE_CURRENT_SOURCE_DIR}/cmake/PruneUnsupportedQtSqlDrivers.cmake\")"
            COMPONENT Runtime
        )
    endif()

    # Re-sign after install-time macdeployqt. macdeployqt embeds new dylibs (Qt
    # frameworks, GDAL, PROJ and all transitive deps) and rewrites their load
    # commands with install_name_tool, which invalidates every code directory it
    # touches.
    #
    # This rule used to be `codesign --force --sign "-" --options runtime --timestamp`
    # and it produced the DMG that macOS rejects with
    #     "SWMMVis.app is damaged and can't be opened."
    # Three bugs, each of which alone is enough to break the bundle:
    #
    #   1. NO --deep.  codesign then signs only the outer bundle and leaves the
    #      nested Qt plugins unsigned, so it ABORTS with:
    #          SWMMVis.app: code object is not signed at all
    #          In subcomponent: .../SWMMVis.app/Contents/PlugIns/...
    #      (The POST_BUILD rule above already passes --deep — this one forgot.)
    #
    #   2. --timestamp on an AD-HOC identity.  A secure timestamp requires a real
    #      Developer ID; ad-hoc signatures cannot carry one. Likewise --options
    #      runtime (Hardened Runtime) is only meaningful for notarized builds.
    #      Both belong exclusively to the real-identity path.
    #
    #   3. No COMMAND_ERROR_IS_FATAL.  So when codesign failed for (1), CMake
    #      ignored it and CPack wrapped an unsigned bundle into a .dmg. The build
    #      went green and shipped a broken app. Signing failures must be FATAL —
    #      on Apple Silicon an invalid signature means the binary will not load
    #      at all, which is exactly what "damaged" means.
    # NOTE: a plain space-separated STRING, not a list. install(CODE) does textual
    # substitution into a generated CMake script, and a list would expand as
    # "--options;runtime;--timestamp" — one mangled argument, not three.
    set(_codesign_notarize_opts "")
    set(_codesign_entitlements "")
    if(NOT _codesign_identity STREQUAL "-")
        # Real Developer ID: enable Hardened Runtime + secure timestamp so the
        # bundle can be notarized.
        set(_codesign_notarize_opts "--options runtime --timestamp")
        # The Hardened Runtime's library validation would refuse the Python
        # extension modules users install into their environments (signed by
        # other teams or ad hoc): SWMMVis and the runtime's executables get
        # packaging/macos/SWMMVis.entitlements.
        set(_codesign_entitlements "${CMAKE_CURRENT_SOURCE_DIR}/packaging/macos/SWMMVis.entitlements")
    endif()

    # As POST_BUILD: SWMMVis Automation's runtime in Contents/Resources first.
    if(TARGET swmmvis_python)
        install(CODE
            "execute_process(COMMAND \"${CMAKE_COMMAND}\"
                \"-DFOLDER=\${CMAKE_INSTALL_PREFIX}/SWMMVis.app/Contents/Resources/swmmvis_python\"
                \"-DIDENTITY=${_codesign_identity}\"
                \"-DOPTIONS=${_codesign_notarize_opts}\"
                \"-DENTITLEMENTS=${_codesign_entitlements}\"
                -P \"${CMAKE_CURRENT_SOURCE_DIR}/cmake/SignMachOFiles.cmake\"
                COMMAND_ERROR_IS_FATAL ANY)"
            COMPONENT Runtime
        )
    endif()

    # And the HydroCouple components beside it. They are staged again first:
    # the install-time macdeployqt above rewrites every .dylib it finds in the
    # bundle, and pointed the folder's engine library at the OpenMP library in
    # Contents/Frameworks, so a host loaded two OpenMP runtimes.
    if(_swmmvis_hydrocouple)
        install(CODE
            "execute_process(COMMAND \"${CMAKE_COMMAND}\"
                \"-DENGINE_PREFIX=${OPENSWMMENGINE_INSTALL_DIR}\"
                \"-DDEST=\${CMAKE_INSTALL_PREFIX}/SWMMVis.app/Contents/Resources/hydrocouple/components\"
                -P \"${_swmmvis_hydrocouple_stage}\"
                COMMAND_ERROR_IS_FATAL ANY)
             execute_process(COMMAND \"${CMAKE_COMMAND}\"
                \"-DFOLDER=\${CMAKE_INSTALL_PREFIX}/SWMMVis.app/Contents/Resources/hydrocouple/components\"
                \"-DIDENTITY=${_codesign_identity}\"
                \"-DOPTIONS=${_codesign_notarize_opts}\"
                -P \"${CMAKE_CURRENT_SOURCE_DIR}/cmake/SignMachOFiles.cmake\"
                COMMAND_ERROR_IS_FATAL ANY)"
            COMPONENT Runtime
        )
    endif()

    # With entitlements, the outer bundle (SWMMVis itself) is signed again
    # without --deep, so they do not spread to every nested library.
    set(_codesign_entitled_bundle "")
    if(_codesign_entitlements)
        set(_codesign_entitled_bundle
            "execute_process(COMMAND
                codesign --force --sign \"${_codesign_identity}\"
                ${_codesign_notarize_opts}
                --entitlements \"${_codesign_entitlements}\"
                \"\${CMAKE_INSTALL_PREFIX}/SWMMVis.app\"
                COMMAND_ERROR_IS_FATAL ANY)")
    endif()

    install(CODE
        "execute_process(COMMAND
            codesign --force --deep --sign \"${_codesign_identity}\"
            ${_codesign_notarize_opts}
            \"\${CMAKE_INSTALL_PREFIX}/SWMMVis.app\"
            COMMAND_ERROR_IS_FATAL ANY)
         ${_codesign_entitled_bundle}
         execute_process(COMMAND
            codesign --verify --deep --strict
            \"\${CMAKE_INSTALL_PREFIX}/SWMMVis.app\"
            COMMAND_ERROR_IS_FATAL ANY)
         message(STATUS \"codesign: bundle signed and verified (identity=${_codesign_identity})\")"
        COMPONENT Runtime
    )

elseif(WIN32)
    find_program(WINDEPLOYQT_EXECUTABLE windeployqt
        HINTS "${Qt6_DIR}/../../../bin"
              "${QT_ROOT_DIR}/bin"
              "$ENV{QT_ROOT_DIR}/bin"
    )
    if(WINDEPLOYQT_EXECUTABLE)
        # POST_BUILD: copy Qt DLLs and plugins to the build output dir
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND "${WINDEPLOYQT_EXECUTABLE}"
                    --no-compiler-runtime
                    "$<TARGET_FILE:SWMMVis>"
            COMMENT "windeployqt: copying Qt DLLs alongside SWMMVis.exe"
            VERBATIM
        )
    else()
        message(WARNING
            "windeployqt not found — Qt DLLs will not be copied. "
            "Set QT_ROOT_DIR or add the Qt bin directory to PATH.")
    endif()

    # Copy all vcpkg runtime DLLs: GDAL, PROJ, GEOS, libcurl, and every other
    # transitive dependency. vcpkg places only runtime DLLs in <triplet>/bin/.
    if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
        set(_vcpkg_bin "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin")
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                    "${_vcpkg_bin}" "$<TARGET_FILE_DIR:SWMMVis>"
            COMMENT "Copying vcpkg DLLs (GDAL and all transitive deps) alongside SWMMVis.exe"
            VERBATIM
        )
    endif()

    # openswmm_engine is a prebuilt IMPORTED package (find_package) — not in
    # vcpkg bin/ — so copy its DLL next to the exe explicitly.
    add_custom_command(TARGET SWMMVis POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:openswmm_engine>"
                "$<TARGET_FILE_DIR:SWMMVis>/"
        COMMENT "Copy openswmm_engine.dll alongside SWMMVis.exe"
        VERBATIM
    )

    # Engine GPU plugin (openswmm_gpu_omp): dlopen()ed by the engine at runtime,
    # so no deploy tool sees it. SurfaceSolverFactory resolves its search root via
    # GetModuleHandleEx on the loaded engine DLL, so the plugin must sit beside
    # openswmm_engine.dll (next to the exe here). The engine package installs the
    # plugin to bin/ on Windows; glob bin/+lib/ to stay layout-agnostic. Also
    # co-locate any libomp the engine ships (the plugin shares the engine's
    # OpenMP runtime; MSVC's vcomp140 is a system DLL and needs no bundling).
    # Absent the plugin, the engine runs 2D on its CPU solver.
    # Any backend (omp / cuda / hip / sycl) — the engine ships whichever it was
    # built with; bundle whatever is present rather than hardcoding omp.
    file(GLOB _swmmvis_gpu_plugin
        "${OPENSWMMENGINE_INSTALL_DIR}/bin/*openswmm_gpu_*.dll"
        "${OPENSWMMENGINE_INSTALL_DIR}/lib/*openswmm_gpu_*.dll")
    # libomp (OpenMP backend) the engine/plugin link against, bundled from the
    # engine package or the deployed engine/plugin fails to load.
    file(GLOB _swmmvis_engine_omp
        "${OPENSWMMENGINE_INSTALL_DIR}/bin/libomp*.dll"
        "${OPENSWMMENGINE_INSTALL_DIR}/lib/libomp*.dll"
        # CUDA runtime, present only when the engine's CUDA plugin links it as
        # a DLL (the engine install copies it beside the plugin then).
        "${OPENSWMMENGINE_INSTALL_DIR}/bin/cudart64_*.dll"
        "${OPENSWMMENGINE_INSTALL_DIR}/lib/cudart64_*.dll")
    if(_swmmvis_gpu_plugin)
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    ${_swmmvis_gpu_plugin} ${_swmmvis_engine_omp}
                    "$<TARGET_FILE_DIR:SWMMVis>/"
            COMMENT "Bundle GPU plugin (openswmm_gpu_omp) alongside SWMMVis.exe"
            VERBATIM
        )
        install(FILES ${_swmmvis_gpu_plugin} ${_swmmvis_engine_omp}
            DESTINATION ${CMAKE_INSTALL_BINDIR}
            COMPONENT Runtime
        )
    else()
        message(WARNING
            "openswmm_gpu_omp plugin not found under ${OPENSWMMENGINE_INSTALL_DIR} "
            "(bin/ or lib/) — large-mesh OpenMP acceleration will be unavailable; "
            "the engine falls back to its CPU 2D solver.")
    endif()

    # Legacy-engine worker executable: launched as a subprocess by the GUI for
    # isolated legacy (EPA-SWMM) runs. Not a link-time dep of SWMMVis, so copy it
    # and the legacy engine DLL it loads next to the exe (libomp is deployed with
    # the engine above) — where findLegacyWorker() and the Windows DLL loader
    # both look first.
    set(_legacy_worker "${OPENSWMMENGINE_INSTALL_DIR}/bin/openswmm-legacy-worker.exe")
    if(EXISTS "${_legacy_worker}")
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_legacy_worker}"
                    "$<TARGET_FILE:OpenSWMMEngine::openswmm_legacy_engine>"
                    "$<TARGET_FILE_DIR:SWMMVis>/"
            COMMENT "Bundle legacy-engine worker + legacy DLL alongside SWMMVis.exe"
            VERBATIM
        )
        install(PROGRAMS "${_legacy_worker}"
            DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT Runtime)
        install(IMPORTED_RUNTIME_ARTIFACTS OpenSWMMEngine::openswmm_legacy_engine
                RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    else()
        message(WARNING
            "openswmm-legacy-worker.exe not found at ${_legacy_worker} — the GUI's "
            "legacy (EPA-SWMM) engine option will fail to start a worker process.")
    endif()

    # EPA SWMM 5.2.4 worker (static, built by cmake/EngineVersions.cmake): copy
    # beside the exe like the 5.3.0 one. Its install rule lives with the target.
    if(TARGET openswmm_legacy_worker_524)
        add_dependencies(SWMMVis openswmm_legacy_worker_524)
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "$<TARGET_FILE:openswmm_legacy_worker_524>"
                    "$<TARGET_FILE_DIR:SWMMVis>/"
            COMMENT "Bundle SWMM 5.2.4 legacy worker alongside SWMMVis.exe"
            VERBATIM
        )
    endif()

    # Refactored-engine command-line runner, so the solver can be driven without
    # the GUI (batch runs, scripting, CI) from a single install:
    #     openswmm.exe model.inp [rpt] [out]
    # Installed beside SWMMVis.exe, where it picks up the engine DLL and the
    # vcpkg runtime DLLs already deployed there.
    set(_openswmm_cli "${OPENSWMMENGINE_INSTALL_DIR}/bin/openswmm.exe")
    if(EXISTS "${_openswmm_cli}")
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_openswmm_cli}" "$<TARGET_FILE_DIR:SWMMVis>/"
            COMMENT "Bundle engine CLI (openswmm.exe) alongside SWMMVis.exe"
            VERBATIM
        )
        install(PROGRAMS "${_openswmm_cli}"
                DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT Runtime)
    else()
        message(WARNING
            "openswmm.exe not found at ${_openswmm_cli} — the packaged app will "
            "not include a standalone command-line runner.")
    endif()

    install(TARGETS SWMMVis     RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    # openswmm_engine is now a prebuilt IMPORTED target (find_package), so it
    # cannot be install(TARGETS)'d — install its runtime artifact (the DLL).
    install(IMPORTED_RUNTIME_ARTIFACTS OpenSWMMEngine::openswmm_engine
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

    if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
        install(DIRECTORY "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin/"
            DESTINATION ${CMAKE_INSTALL_BINDIR}
            FILES_MATCHING PATTERN "*.dll"
        )
    endif()

    if(WINDEPLOYQT_EXECUTABLE)
        install(CODE
            "execute_process(COMMAND
                \"${WINDEPLOYQT_EXECUTABLE}\"
                --no-compiler-runtime
                \"\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/SWMMVis.exe\")"
            COMPONENT Runtime
        )
    endif()

else()
    # Linux
    if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
        set(_vcpkg_lib "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/lib")

        # POST_BUILD: copy vcpkg .so files; the helper follows symlink chains so
        # physical files (not dangling absolute-path symlinks) land in the build dir.
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND ${CMAKE_COMMAND}
                    "-DVCPKG_LIB_DIR=${_vcpkg_lib}"
                    "-DOUTPUT_DIR=$<TARGET_FILE_DIR:SWMMVis>"
                    -P "${CMAKE_SOURCE_DIR}/cmake/CopyVcpkgLibs.cmake"
            COMMENT "Copying vcpkg shared libraries (GDAL and all transitive deps)"
            VERBATIM
        )

        # INSTALL: same set of .so files into the install lib dir
        install(CODE
            "file(GLOB _so_files LIST_DIRECTORIES false
                \"${_vcpkg_lib}/*.so\" \"${_vcpkg_lib}/*.so.*\")
            foreach(_lib IN LISTS _so_files)
                file(INSTALL \"\${_lib}\"
                    DESTINATION \"\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}\"
                    FOLLOW_SYMLINK_CHAIN)
            endforeach()"
            COMPONENT Runtime
        )
    endif()

    # openswmm_engine is a prebuilt IMPORTED package (find_package) — copy its
    # .so next to the exe explicitly.
    add_custom_command(TARGET SWMMVis POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:openswmm_engine>"
                "$<TARGET_FILE_DIR:SWMMVis>/"
        COMMENT "Copy openswmm_engine shared library alongside SWMMVis"
        VERBATIM
    )

    # Engine GPU plugin (openswmm_gpu_omp): dlopen()ed by the engine at runtime,
    # so no deploy tool sees it. SurfaceSolverFactory resolves its search root via
    # dladdr on the loaded engine .so, so the plugin must sit beside the engine
    # lib — next to the exe in the build tree, and in LIBDIR in the install tree
    # (where the engine .so installs, and where the AppImage's `cp -r dist/*`
    # lands it under usr/lib so linuxdeploy then resolves the plugin's own deps,
    # e.g. libgomp). The plugin otherwise shares the engine's already-loaded
    # OpenMP runtime. The engine package installs the plugin to lib/ on Linux;
    # glob lib/+bin/ to stay layout-agnostic. Absent the plugin, the engine runs
    # 2D on its CPU solver.
    # Any backend (omp / cuda / hip / sycl), as on Windows, plus the CUDA
    # runtime the engine install copies beside its CUDA plugin.
    file(GLOB _swmmvis_gpu_plugin
        "${OPENSWMMENGINE_INSTALL_DIR}/lib/*openswmm_gpu_*.so*"
        "${OPENSWMMENGINE_INSTALL_DIR}/bin/*openswmm_gpu_*.so*"
        "${OPENSWMMENGINE_INSTALL_DIR}/lib/libcudart.so*"
        "${OPENSWMMENGINE_INSTALL_DIR}/bin/libcudart.so*")
    if(_swmmvis_gpu_plugin)
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    ${_swmmvis_gpu_plugin}
                    "$<TARGET_FILE_DIR:SWMMVis>/"
            COMMENT "Bundle GPU plugin (openswmm_gpu_omp) alongside the engine lib"
            VERBATIM
        )
        install(FILES ${_swmmvis_gpu_plugin}
            DESTINATION ${CMAKE_INSTALL_LIBDIR}
            COMPONENT Runtime
        )
    else()
        message(WARNING
            "openswmm_gpu_omp plugin not found under ${OPENSWMMENGINE_INSTALL_DIR} "
            "(lib/ or bin/) — large-mesh OpenMP acceleration will be unavailable; "
            "the engine falls back to its CPU 2D solver.")
    endif()

    # Legacy-engine worker executable (subprocess for isolated legacy (EPA-SWMM)
    # runs). Not a link-time dep of SWMMVis, so copy it and the legacy engine .so
    # it loads next to the exe (libgomp is handled by linuxdeploy/AppImage, as for
    # the GPU plugin). findLegacyWorker() looks beside the binary, and the
    # worker's $ORIGIN RUNPATH resolves the co-located .so in the build tree
    # ($ORIGIN/../lib → LIBDIR in the install tree).
    set(_legacy_worker "${OPENSWMMENGINE_INSTALL_DIR}/bin/openswmm-legacy-worker")
    if(EXISTS "${_legacy_worker}")
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_legacy_worker}"
                    "$<TARGET_FILE:OpenSWMMEngine::openswmm_legacy_engine>"
                    "$<TARGET_FILE_DIR:SWMMVis>/"
            COMMENT "Bundle legacy-engine worker + legacy .so alongside SWMMVis"
            VERBATIM
        )
    else()
        message(WARNING
            "openswmm-legacy-worker not found at ${_legacy_worker} — the GUI's "
            "legacy (EPA-SWMM) engine option will fail to start a worker process.")
    endif()

    # EPA SWMM 5.2.4 worker (static, built by cmake/EngineVersions.cmake): copy
    # beside the binary like the 5.3.0 one. libgomp is handled by linuxdeploy as
    # for the GPU plugin. Its install rule lives with the target.
    if(TARGET openswmm_legacy_worker_524)
        add_dependencies(SWMMVis openswmm_legacy_worker_524)
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "$<TARGET_FILE:openswmm_legacy_worker_524>"
                    "$<TARGET_FILE_DIR:SWMMVis>/"
            COMMENT "Bundle SWMM 5.2.4 legacy worker alongside SWMMVis"
            VERBATIM
        )
    endif()

    # Refactored-engine command-line runner, so the solver can be driven without
    # the GUI (batch runs, scripting, CI) from a single install:
    #     openswmm model.inp [rpt] [out]
    # The engine builds it with an "$ORIGIN;$ORIGIN/../lib" RUNPATH, which
    # resolves the co-located .so in the build tree and LIBDIR in the install
    # tree — the same layout SWMMVis and the legacy worker already rely on.
    set(_openswmm_cli "${OPENSWMMENGINE_INSTALL_DIR}/bin/openswmm")
    if(EXISTS "${_openswmm_cli}")
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_openswmm_cli}" "$<TARGET_FILE_DIR:SWMMVis>/"
            COMMENT "Bundle engine CLI (openswmm) alongside SWMMVis"
            VERBATIM
        )
    else()
        message(WARNING
            "openswmm CLI not found at ${_openswmm_cli} — the packaged app will "
            "not include a standalone command-line runner.")
    endif()

    set_target_properties(SWMMVis PROPERTIES
        BUILD_RPATH   "$ORIGIN"
        INSTALL_RPATH "$ORIGIN"
    )

    # Qt plugins: Qt needs a platforms/ plugin to show any window at all, plus
    # imageformats/ (SVG), xcbglintegrations/ (OpenGL on X11), and styles/.
    # On Linux there is no deploy tool equivalent to macdeployqt/windeployqt,
    # so we locate and copy the required plugin directories manually.
    get_target_property(_qt_qmake Qt6::qmake IMPORTED_LOCATION)
    if(_qt_qmake)
        execute_process(
            COMMAND "${_qt_qmake}" -query QT_INSTALL_PLUGINS
            OUTPUT_VARIABLE _qt_plugins_dir
            OUTPUT_STRIP_TRAILING_WHITESPACE
        )
        if(IS_DIRECTORY "${_qt_plugins_dir}")
            foreach(_plugin_subdir IN ITEMS platforms imageformats xcbglintegrations styles)
                if(IS_DIRECTORY "${_qt_plugins_dir}/${_plugin_subdir}")
                    add_custom_command(TARGET SWMMVis POST_BUILD
                        COMMAND ${CMAKE_COMMAND} -E copy_directory
                                "${_qt_plugins_dir}/${_plugin_subdir}"
                                "$<TARGET_FILE_DIR:SWMMVis>/plugins/${_plugin_subdir}"
                        COMMENT "Copying Qt plugin directory: ${_plugin_subdir}"
                        VERBATIM
                    )
                    install(DIRECTORY "${_qt_plugins_dir}/${_plugin_subdir}"
                        DESTINATION ${CMAKE_INSTALL_BINDIR}/plugins/${_plugin_subdir}
                        COMPONENT Runtime
                    )
                endif()
            endforeach()

            # qt.conf tells the Qt runtime where to find plugins relative to
            # the executable. Without it Qt looks in the system Qt install dir.
            set(_qt_conf "${CMAKE_CURRENT_BINARY_DIR}/qt.conf")
            file(WRITE "${_qt_conf}" "[Paths]\nPlugins = plugins\n")
            add_custom_command(TARGET SWMMVis POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${_qt_conf}" "$<TARGET_FILE_DIR:SWMMVis>/qt.conf"
                COMMENT "Deploy qt.conf (plugins path)"
                VERBATIM
            )
            install(FILES "${_qt_conf}"
                DESTINATION ${CMAKE_INSTALL_BINDIR}
                COMPONENT Runtime
            )
        endif()
        unset(_qt_plugins_dir)
    endif()
    unset(_qt_qmake)

    install(TARGETS SWMMVis     RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    # openswmm_engine is now a prebuilt IMPORTED target (find_package), so it
    # cannot be install(TARGETS)'d — install its runtime artifact (the .so).
    install(IMPORTED_RUNTIME_ARTIFACTS OpenSWMMEngine::openswmm_engine
            LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
    # Legacy worker → BINDIR (beside SWMMVis for findLegacyWorker); legacy .so →
    # LIBDIR (beside the engine .so, resolved via the worker's $ORIGIN/../lib).
    if(EXISTS "${_legacy_worker}")
        install(PROGRAMS "${_legacy_worker}"
                DESTINATION ${CMAKE_INSTALL_BINDIR})
        install(IMPORTED_RUNTIME_ARTIFACTS OpenSWMMEngine::openswmm_legacy_engine
                LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
    endif()
    # Engine CLI → BINDIR (beside SWMMVis); its $ORIGIN/../lib RUNPATH finds the
    # engine .so installed in LIBDIR above.
    if(EXISTS "${_openswmm_cli}")
        install(PROGRAMS "${_openswmm_cli}"
                DESTINATION ${CMAKE_INSTALL_BINDIR})
    endif()
endif()

# ── QPropertyModel runtime library (issue #9) ────────────────────────────────
# QPropertyModel arrives via FetchContent (cmake/FetchQPropertyModel.cmake), so
# it builds into _deps/qpropertymodel-build/ and nothing puts it beside the
# executable: windeployqt only knows Qt's own DLLs, and the explicit copies
# above cover openswmm_engine and its GPU plugin. SWMMVis links it directly —
# `dumpbin /dependents SWMMVis.exe` lists QPropertyModel.dll — so a run from a
# clean build directory died immediately with STATUS_DLL_NOT_FOUND
# (0xC0000135) until the DLL was copied in by hand.
#
# macdeployqt already deploys this linked library on macOS, before signing.
# Copying it again here modifies nested code AFTER codesign and invalidates
# both the build bundle and (for the install rule) the installed bundle.
#
# Guarded on the target being a SHARED library — QPropertyModel can be built
# static, and then there is no runtime artifact to place and $<TARGET_FILE:…>
# would name an import/archive file instead.
if(TARGET QPropertyModel AND NOT APPLE)
    get_target_property(_qpm_type QPropertyModel TYPE)
    if(_qpm_type STREQUAL "SHARED_LIBRARY")
        add_custom_command(TARGET SWMMVis POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "$<TARGET_FILE:QPropertyModel>"
                    "$<TARGET_FILE_DIR:SWMMVis>/"
            COMMENT "Copy QPropertyModel alongside SWMMVis"
            VERBATIM
        )
        install(FILES "$<TARGET_FILE:QPropertyModel>"
            DESTINATION ${CMAKE_INSTALL_BINDIR}
            COMPONENT Runtime)
    endif()
endif()

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(SWMMVis)
endif()

# ── Unit Tests ──────────────────────────────────────────────────────────────
if(SWMMVIS_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# ── Doxygen ─────────────────────────────────────────────────────────────────
find_package(Doxygen OPTIONAL_COMPONENTS dot)
if(DOXYGEN_FOUND)
    add_custom_target(doc
        COMMAND ${DOXYGEN_EXECUTABLE} ${PROJECT_SOURCE_DIR}/docs/Doxyfile
        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/docs
        COMMENT "Generating GUI documentation, including the extension SDK"
        VERBATIM
    )
endif()

# ── Packaging (CPack) ────────────────────────────────────────────────────────
# Monolithic: stage every component into ONE prefix. The install rules span
# two components (Runtime + Unspecified, e.g. install(TARGETS SWMMVis) carries
# no COMPONENT), and per-component staging breaks the install-time windeployqt
# step — it runs in the Runtime prefix where SWMMVis.exe (Unspecified) does
# not exist, so the package ships without Qt DLLs.
set(CPACK_MONOLITHIC_INSTALL ON)
set(CPACK_PACKAGE_NAME              "SWMMVis")
set(CPACK_PACKAGE_VENDOR            "hydrocouple.org")
set(CPACK_PACKAGE_VERSION           "${PROJECT_VERSION}${PROJECT_VERSION_SUFFIX}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(CPACK_RESOURCE_FILE_LICENSE     "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_STRIP_FILES               TRUE)

if(APPLE)
    set(CPACK_GENERATOR "DragNDrop")
    # The image holds the app alone. The other components (the extension SDK, and the headers and
    # libraries that HydroCoupleOgc and QPropertyModel install for developers) would show beside it,
    # and Apple's notary service rejects the image for their unsigned libraries.
    set(CPACK_INSTALL_CMAKE_PROJECTS "${CMAKE_BINARY_DIR};${CMAKE_PROJECT_NAME};Runtime;/")
    set(CPACK_DMG_VOLUME_NAME   "SWMMVis ${PROJECT_VERSION}")
    # Display GPLv3 text when the DMG is mounted (satisfies license-visibility
    # requirement for binary redistribution). CMake 3.17+ handles the hdiutil
    # SLA resource embedding; this project requires 3.21+ so it is safe.
    set(CPACK_DMG_SLA_FILE      "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
    set(CPACK_DMG_VOLUME_ICON   "${CMAKE_CURRENT_SOURCE_DIR}/resources/swmmvis.icns")

elseif(WIN32)
    set(CPACK_GENERATOR "NSIS")

    # ── NSIS installer metadata ──────────────────────────────────────────────
    set(CPACK_NSIS_PACKAGE_NAME         "SWMMVis ${PROJECT_VERSION}${PROJECT_VERSION_SUFFIX}")
    set(CPACK_NSIS_DISPLAY_NAME         "SWMMVis ${PROJECT_VERSION}${PROJECT_VERSION_SUFFIX}")
    set(CPACK_PACKAGE_INSTALL_DIRECTORY "SWMMVis")
    set(CPACK_NSIS_INSTALL_ROOT         "$PROGRAMFILES64")
    set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
    set(CPACK_NSIS_MODIFY_PATH          OFF)
    set(CPACK_NSIS_URL_INFO_ABOUT       "https://github.com/hydrocouple/openswmm.gui")
    set(CPACK_NSIS_CONTACT              "calebgh@gmail.com")
    set(CPACK_NSIS_HELP_LINK            "https://hydrocouple.org/openswmm.gui")
    # Path relative to install root, NSIS backslash syntax (double-escaped for CMake)
    set(CPACK_NSIS_INSTALLED_ICON_NAME  "bin\\\\SWMMVis.exe")
    set(CPACK_NSIS_MUI_ICON             "${CMAKE_CURRENT_SOURCE_DIR}/resources/swmmvis.ico")
    set(CPACK_NSIS_MUI_UNIICON          "${CMAKE_CURRENT_SOURCE_DIR}/resources/swmmvis.ico")
    # Raw NSIS script inserted verbatim — backslashes need \\\\ in CMake string
    set(CPACK_NSIS_CREATE_ICONS_EXTRA
        "CreateShortcut '$DESKTOP\\\\SWMMVis.lnk' '$INSTDIR\\\\bin\\\\SWMMVis.exe'")
    set(CPACK_NSIS_DELETE_ICONS_EXTRA
        "Delete '$DESKTOP\\\\SWMMVis.lnk'")
    # License page is shown automatically because CPACK_RESOURCE_FILE_LICENSE is set above.

else()
    # TGZ for direct distribution. A portable AppImage is built separately
    # in CI via linuxdeploy (see .github/workflows/build_and_test.yml).
    set(CPACK_GENERATOR "TGZ")
endif()

include(CPack)
