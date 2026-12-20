#
# tests/unit/CMakeLists.txt
#
# Each call to add_swmmvis_unit_test() produces one CTest-registered executable.
# Pass the test .cpp file plus any production .cpp files it needs as ARGN.
# All targets link Qt6::Core and Qt6::Test; no widget dependencies.
#

# Helper — compile test + listed sources into one executable, register with CTest
function(add_swmmvis_unit_test TEST_NAME)
    set(test_sources ${ARGN})
    set(uses_meshkit FALSE)
    foreach(source IN LISTS ARGN)
        string(FIND "${source}" "${meshkit_SOURCE_DIR}/" _meshkit_source)
        if(_meshkit_source EQUAL 0)
            list(REMOVE_ITEM test_sources "${source}")
            set(uses_meshkit TRUE)
        endif()
    endforeach()
    add_executable(${TEST_NAME} ${test_sources})
    if(uses_meshkit)
        target_link_libraries(${TEST_NAME} PRIVATE meshkit::core_qt meshkit::io_qt)
    endif()
    target_include_directories(${TEST_NAME} PRIVATE ${PROJECT_SOURCE_DIR}/include)
    # meshkit::runtime: several app headers and sources under include/mesh and src/mesh include
    # MeshKit headers (mesh/meshcellgeom.h, mesh/meshresult.h), as the GUI test helper assumes.
    target_link_libraries(${TEST_NAME}
        PRIVATE
            meshkit::runtime
            GTest::gtest
            GTest::gtest_main
            Qt6::Core
            Qt6::Test
    )
    add_test(
        NAME    ${TEST_NAME}
        COMMAND ${TEST_NAME}
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/data
    )
    set_tests_properties(${TEST_NAME} PROPERTIES LABELS "unit")

    # Runtime env: Windows DLL search path + PROJ/GDAL data dirs. Without the DLL
    # path the loader cannot find openswmm.engine.dll and the test HANGS at load;
    # without PROJ_DATA/GDAL_DATA every CRS operation fails with "Cannot find
    # proj.db". See tests/CMakeLists.txt for the full explanation.
    if(SWMMVIS_TEST_ENV)
        set_tests_properties(${TEST_NAME} PROPERTIES
            ENVIRONMENT_MODIFICATION "${SWMMVIS_TEST_ENV}")
    endif()
endfunction()

# ---- Test targets ----
# Add the corresponding production .cpp when the class is implemented.

add_swmmvis_unit_test(test_unitsystem
    test_unitsystem.cpp
    # ${PROJECT_SOURCE_DIR}/src/core/unitsystem.cpp   # uncomment when implemented
)

add_swmmvis_unit_test(test_numberformat
    test_numberformat.cpp
    ${PROJECT_SOURCE_DIR}/src/plot/numberformat.cpp
)

add_swmmvis_unit_test(test_projectserializer
    test_projectserializer.cpp
    # ${PROJECT_SOURCE_DIR}/src/project/projectserializer.cpp
)

add_swmmvis_unit_test(test_calibrationstats
    test_calibrationstats.cpp
    # ${PROJECT_SOURCE_DIR}/src/calibration/calibrationmanager.cpp
)

add_swmmvis_unit_test(test_thememanager
    test_thememanager.cpp
    # ${PROJECT_SOURCE_DIR}/src/theming/thememanager.cpp
)

# ---- Basemap tests (schema v3 / AB-2) ----

find_package(OpenSSL QUIET)

add_swmmvis_unit_test(test_basemapcrypto
    test_basemapcrypto.cpp
    ${PROJECT_SOURCE_DIR}/src/core/basemapcrypto.cpp
)
if(OpenSSL_FOUND OR OPENSSL_FOUND)
    target_link_libraries(test_basemapcrypto PRIVATE OpenSSL::SSL OpenSSL::Crypto)
endif()

add_swmmvis_unit_test(test_basemapconnectionstore
    test_basemapconnectionstore.cpp
    ${PROJECT_SOURCE_DIR}/include/connections/basemapconnectionstore.h
    ${PROJECT_SOURCE_DIR}/src/core/basemapcrypto.cpp
    ${PROJECT_SOURCE_DIR}/src/connections/basemapconnectionstore.cpp
)
if(OpenSSL_FOUND OR OPENSSL_FOUND)
    target_link_libraries(test_basemapconnectionstore PRIVATE OpenSSL::SSL OpenSSL::Crypto)
endif()

add_swmmvis_unit_test(test_projectserializer_basemaps
    test_projectserializer_basemaps.cpp
    # No production .cpp needed — only tests JSON structure and kCurrentSchemaVersion.
)

add_swmmvis_unit_test(test_projectserializer_paths
    test_projectserializer_paths.cpp
    # No production .cpp needed — toRelativePath / resolveStoredPath are
    # inline static methods on ProjectSerializer (Slice AA-3.2).
)

# Slice RA.4 — Save-As path normalizer. Pure function, no widget deps.
add_swmmvis_unit_test(test_saveaspathnormalizer
    test_saveaspathnormalizer.cpp
    ${PROJECT_SOURCE_DIR}/src/project/saveaspathnormalizer.cpp
)

# Slice QB.5 — Run-path resolver (Strategy C, GUI-only). Pure function,
# no widget or QSettings dependency in the core resolver — the
# resolveRunOutputPathFromSettings wrapper is a thin shim and is covered
# by higher-level integration tests once a QSettings sandbox is wired.
add_swmmvis_unit_test(test_runpathresolver
    test_runpathresolver.cpp
    ${PROJECT_SOURCE_DIR}/src/simulation/runpathresolver.cpp
)
# moveProjectSettings writes QSettings; the test points them at a reviewable
# INI sandbox in the build tree instead of the user's real preferences.
target_compile_definitions(test_runpathresolver PRIVATE
    SWMMVIS_TEST_SETTINGS_DIR="${CMAKE_BINARY_DIR}/tests/unit/output/settings_sandbox")

# Slice BE — section-aware .rpt parser for the Report Viewer. Exercised
# against a real engine-written report (data/weir_culvert.rpt) so the
# indented / column-annotated header style is locked in.
add_swmmvis_unit_test(test_rptparser
    test_rptparser.cpp
    ${PROJECT_SOURCE_DIR}/src/io/rptparser.cpp
)

# Slice QA — OutputStatsRegistry smoke. Full register/unregister coverage
# with real SWMMResultsLayer instances lives in the GUI integration suite
# once .out fixtures are reused; here we lock in the API surface.
add_swmmvis_unit_test(test_outputstatsregistry
    test_outputstatsregistry.cpp
    ${PROJECT_SOURCE_DIR}/include/output/outputstatsregistry.h
    ${PROJECT_SOURCE_DIR}/src/output/outputstatsregistry.cpp
)
# Needs Qt6::Gui because outputstatsregistry.cpp's transitive includes
# (swmmresultslayer.h → openswmmvislayer.h) pull in <QPaintDevice>. Needs
# openswmm_engine because the same chain pulls in swmmmodellayer.h which
# pulls in <openswmm/engine/openswmm_callbacks.h>. meshkit::runtime: the chain
# also reaches preferencesmanager.h, which includes MeshKit's mesh/meshresolution.h.
target_link_libraries(test_outputstatsregistry PRIVATE Qt6::Gui openswmm_engine meshkit::runtime)

# Slice RB.5 — Sidecar auto-create regression coverage (sidecarPathFor +
# Preferences/AutoCreateOswpOnOpen default). The full integration tests
# (SWMMVisProjectWindow::saveAs writes sidecar; openSingleINP creates
# missing sidecar) live with the higher-level GUI suite once the
# project-window scaffolding lands.
add_swmmvis_unit_test(test_sidecar_autocreate
    test_sidecar_autocreate.cpp
    # No production .cpp needed — sidecarPathFor is inline in the header.
)

# Slice Z.2 — WHERE-clause parser/evaluator for the Attribute Table.
# Pure Qt; no engine/widget deps.
add_swmmvis_unit_test(test_queryparser
    test_queryparser.cpp
    ${PROJECT_SOURCE_DIR}/src/core/queryparser.cpp
)

# Slice BC, Stage 1 — Yen's k-shortest-simple-paths over an abstract graph.
add_swmmvis_unit_test(test_profilerouter
    test_profilerouter.cpp
    ${PROJECT_SOURCE_DIR}/src/plot/profilerouter.cpp
)

# Slice §V.VA — Mesh Editing Toolbar foundation: pure helpers, no layer
# dependency (MeshObjectRef factories take a source-path QString).
add_swmmvis_unit_test(test_meshobjectref
    test_meshobjectref.cpp
    ${PROJECT_SOURCE_DIR}/include/mesh/meshobjectref.h
    ${PROJECT_SOURCE_DIR}/src/mesh/meshobjectref.cpp
)

add_swmmvis_unit_test(test_meshbctype
    test_meshbctype.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshbctype.h
    ${meshkit_SOURCE_DIR}/src/mesh/meshbctype.cpp
)

# CSR-backed spatial index used by SWMM2DMeshLayer to cull triangles /
# edges to the visible map extent. Extracted from the layer's nested
# struct so this test can link only the index source, with no widget /
# engine / renderer dependencies.
add_swmmvis_unit_test(test_meshspatialgrid
    test_meshspatialgrid.cpp
    ${PROJECT_SOURCE_DIR}/include/layers/meshspatialgrid.h
    ${PROJECT_SOURCE_DIR}/src/layers/meshspatialgrid.cpp
)

# Slice §V.VF adapter unit tests — DEFERRED to §V.VF.2 GUI integration
# suite (requires linking SWMM2DMeshLayer + its renderer / layer
# transitive cascade). The adapter classes themselves are verified by
# the SWMMVis target's compile of meshvertexpropertyadapter.cpp +
# meshedgepropertyadapter.cpp (Q_PROPERTY / MOC validity).

# Slice §V.VD.1 — [2D_BOUNDARY_CONDITIONS] writer / reader round-trip.
# [2D_MESH_FILE] reference tokens are relative to the .inp, including `../`
# forms for a mesh kept outside the model folder.
add_swmmvis_unit_test(test_inpmeshwriter_relpath
    test_inpmeshwriter_relpath.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshbctype.h
    ${meshkit_SOURCE_DIR}/include/mesh/inpmeshwriter.h
    ${meshkit_SOURCE_DIR}/src/mesh/meshbctype.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/inpmeshwriter.cpp
    # The writer emits the GG0a [2D_INFILTRATION*] family, so it needs the
    # mesh::infil* token/mask helpers.
    ${meshkit_SOURCE_DIR}/include/mesh/meshinfil.h
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp
)

add_swmmvis_unit_test(test_meshinpbcroundtrip
    test_meshinpbcroundtrip.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshbctype.h
    ${meshkit_SOURCE_DIR}/include/mesh/meshedgebc.h
    ${meshkit_SOURCE_DIR}/include/mesh/inpmeshreader.h
    ${meshkit_SOURCE_DIR}/include/mesh/inpmeshwriter.h
    ${meshkit_SOURCE_DIR}/src/mesh/meshbctype.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/inpmeshreader.cpp
    # inpmeshreader/inpmeshwriter parse and emit the per-cell
    # [2D_INFILTRATION*] rows via the mesh::infil*Token helpers.
    ${meshkit_SOURCE_DIR}/include/mesh/meshinfil.h
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/inpmeshwriter.cpp
)

# Edge-case snapshots for the mesh reader (plan §5 Phase 1 (b)): 64 generated inputs, each
# result compared with tests/unit/data/inpmeshreader_edgecases/<case>.txt (pinned to the former
# reader's behavior; MESH_EDGE_GOLDEN_WRITE=1 rewrites them for a deliberate change).
add_swmmvis_unit_test(test_inpmeshreader_edgecases
    test_inpmeshreader_edgecases.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/inpmeshreader.h
)
target_compile_definitions(test_inpmeshreader_edgecases PRIVATE
    MESH_EDGE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# Channel burn-in, phase P0: section reconstruction, thalweg anchoring,
# longitudinal bed interpolation and inter-section blending. Pure geometry —
# no GDAL, no engine, no widgets (CHANNEL_BURN_IN_PLAN_2026-09-21.md §8 V1).
add_swmmvis_unit_test(test_channelburnprofile
    test_channelburnprofile.cpp
    ${PROJECT_SOURCE_DIR}/include/mesh/channelburnprofile.h
    ${PROJECT_SOURCE_DIR}/src/mesh/channelburnprofile.cpp
)

# Channel burn-in, phase P1: corridor projection and the per-pixel rule.
# Gates V2 (invariants) and V3 (units / frames) on a synthetic grid — the
# invariants are properties of the rule, not of GDAL.
add_swmmvis_unit_test(test_channelburn_rule
    test_channelburn_rule.cpp
    ${PROJECT_SOURCE_DIR}/include/mesh/channelburn.h
    ${PROJECT_SOURCE_DIR}/src/mesh/channelburn.cpp
    ${PROJECT_SOURCE_DIR}/src/mesh/channelburnprofile.cpp
)

# Channel burn-in, phase P1: the burned-DEM round trip on a real GeoTIFF.
# Artifacts (synthetic DEM, burned copy, report CSV) land in the repo so a
# failure leaves something openable in a GIS (CLAUDE.md §4.1).
add_swmmvis_unit_test(test_burnedrasterwriter
    test_burnedrasterwriter.cpp
    ${PROJECT_SOURCE_DIR}/include/mesh/burnedrasterwriter.h
    ${PROJECT_SOURCE_DIR}/src/mesh/burnedrasterwriter.cpp
    ${PROJECT_SOURCE_DIR}/src/mesh/channelburn.cpp
    ${PROJECT_SOURCE_DIR}/src/mesh/channelburnprofile.cpp
)
target_link_libraries(test_burnedrasterwriter PRIVATE GDAL::GDAL)
target_compile_definitions(test_burnedrasterwriter
    PRIVATE CHANNELBURN_OUT_DIR="${PROJECT_SOURCE_DIR}/tests/unit/data/channelburn_artifacts")

# Footprint conditioning (MESH_REGIONAL_TRIQUAD_PLAN D-R3): close/open/
# simplify the meshing region at the minimum cell size.
add_swmmvis_unit_test(test_boundaryconditioning
    test_boundaryconditioning.cpp
    ${PROJECT_SOURCE_DIR}/include/mesh/boundaryconditioning.h
    ${PROJECT_SOURCE_DIR}/src/mesh/boundaryconditioning.cpp
)
target_link_libraries(test_boundaryconditioning PRIVATE GDAL::GDAL Qt6::Concurrent)

# Channel burn-in, phases P2/P3: the corridor lattice and its mesh products.
# Gates V5 (conformal lattice, exact z), V6 (all-quad corridor) and V7 (the
# densification guard). Needs Qt6::Gui for QPolygonF, and meshpatch/
# meshquadregion for validate() / ringIsSimple().
add_swmmvis_unit_test(test_channelburnlattice
    test_channelburnlattice.cpp
    ${PROJECT_SOURCE_DIR}/include/mesh/channelburnlattice.h
    ${PROJECT_SOURCE_DIR}/src/mesh/channelburnlattice.cpp
    ${PROJECT_SOURCE_DIR}/src/mesh/channelburnprofile.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshpatch.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadregion.cpp
)
target_link_libraries(test_channelburnlattice PRIVATE Qt6::Gui)

# Channel burn-in end to end: a real engine-parsed deck plus a real raster,
# through resolve → profile → burn → lattice → patch. The deck is US-units and
# the DEM is meters, so the zConversionFactor path is exercised in anger.
if(TARGET openswmm_engine)
    add_swmmvis_unit_test(test_channelburn_endtoend
        test_channelburn_endtoend.cpp
        ${PROJECT_SOURCE_DIR}/src/mesh/burnedrasterwriter.cpp
        ${PROJECT_SOURCE_DIR}/src/mesh/channelburn.cpp
        ${PROJECT_SOURCE_DIR}/src/mesh/channelburnlattice.cpp
        ${PROJECT_SOURCE_DIR}/src/mesh/channelburnprofile.cpp
        ${PROJECT_SOURCE_DIR}/src/mesh/channelburnselector.cpp
        ${meshkit_SOURCE_DIR}/src/mesh/meshpatch.cpp
        ${meshkit_SOURCE_DIR}/src/mesh/meshquadregion.cpp
        ${PROJECT_SOURCE_DIR}/src/core/queryparser.cpp
        ${PROJECT_SOURCE_DIR}/src/ui/sectionview/xsectsampler.cpp
    )
    target_link_libraries(test_channelburn_endtoend
        PRIVATE Qt6::Gui GDAL::GDAL openswmm_engine)
    target_compile_definitions(test_channelburn_endtoend PRIVATE
        SWMMVIS_BURNE2E_FIXTURE_DIR="${PROJECT_SOURCE_DIR}/tests/unit/data"
        SWMMVIS_BURNE2E_OUTPUT_DIR="${PROJECT_SOURCE_DIR}/tests/output/channel_burn")
endif()

# Channel burn-in D-H: the .oswp round trip for the tab's settings. Header-only
# converters, so this links neither the serializer .cpp nor the layer stack.
add_swmmvis_unit_test(test_channelburn_persist
    test_channelburn_persist.cpp
    ${PROJECT_SOURCE_DIR}/include/project/projectserializer.h
)

# Channel burn-in, phases P4/P5: what happens to the 1D network, and where a
# channel meets the domain edge. Both are the PURE half — applying the plan
# needs SWMMModelLayer + MapUndoStack and lives in the GUI suite.
add_swmmvis_unit_test(test_channelburnnetwork
    test_channelburnnetwork.cpp
    ${PROJECT_SOURCE_DIR}/include/mesh/channelburnnetwork.h
    ${PROJECT_SOURCE_DIR}/include/mesh/channelburnboundary.h
    ${PROJECT_SOURCE_DIR}/src/mesh/channelburnnetwork.cpp
    ${PROJECT_SOURCE_DIR}/src/mesh/channelburnboundary.cpp
    ${PROJECT_SOURCE_DIR}/src/mesh/channelburnprofile.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadregion.cpp
)
target_link_libraries(test_channelburnnetwork PRIVATE Qt6::Gui)

# Coincident-node matching behind the mesh toolbar's Auto-couple action.
# Pure functions over MeshResult — no layer / widget / engine deps.
add_swmmvis_unit_test(test_meshautocouple
    test_meshautocouple.cpp
    ${PROJECT_SOURCE_DIR}/include/mesh/meshautocouple.h
    ${PROJECT_SOURCE_DIR}/src/mesh/meshautocouple.cpp
)

# Boundary-edge graph behind Ctrl-click shortest-path edge selection.
add_swmmvis_unit_test(test_meshboundarygraph
    test_meshboundarygraph.cpp
    ${PROJECT_SOURCE_DIR}/include/mesh/meshboundarygraph.h
    ${PROJECT_SOURCE_DIR}/src/mesh/meshboundarygraph.cpp
)

# Cell-area statistics for the mesh Metadata tab (Plan Part A).
add_swmmvis_unit_test(test_meshcellstats
    test_meshcellstats.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshcellstats.h
    ${meshkit_SOURCE_DIR}/src/mesh/meshcellstats.cpp
)

# Node→mesh remapping (Plan Part C.1): coincident → vertex coupling,
# interior → cell coupling, multiple nodes per cell, outside → unmatched.
add_swmmvis_unit_test(test_meshnodemapper
    test_meshnodemapper.cpp
    ${PROJECT_SOURCE_DIR}/include/mesh/meshnodemapper.h
    ${PROJECT_SOURCE_DIR}/src/mesh/meshnodemapper.cpp
    ${PROJECT_SOURCE_DIR}/include/mesh/meshautocouple.h
    ${PROJECT_SOURCE_DIR}/src/mesh/meshautocouple.cpp
    ${PROJECT_SOURCE_DIR}/include/layers/meshspatialgrid.h
    ${PROJECT_SOURCE_DIR}/src/layers/meshspatialgrid.cpp
)

# The mapper consumes the extracted mesh data and cell geometry helpers.
target_link_libraries(test_meshnodemapper PRIVATE meshkit::core_qt)

# Remap's read-only 2D-aquifer preview: node / seeping-conduit / subcatchment
# shares inside the mesh (INFILTRATION_TO_2D_AQUIFER_AND_REMAP_PLAN Step 2).
add_swmmvis_unit_test(test_meshgwpreview
    test_meshgwpreview.cpp
    ${PROJECT_SOURCE_DIR}/include/mesh/meshgwpreview.h
    ${PROJECT_SOURCE_DIR}/src/mesh/meshgwpreview.cpp
    ${PROJECT_SOURCE_DIR}/include/layers/meshspatialgrid.h
    ${PROJECT_SOURCE_DIR}/src/layers/meshspatialgrid.cpp
)

# Mesh-edit persistence — layer edits pushed into the engine survive the
# .inp write (vertex Z / conveyance / BC), with Manning's n + coupling kept.
# Needs the real engine, so it is only built when the engine target exists.
if(TARGET openswmm_engine)
    add_swmmvis_unit_test(test_meshenginesync
        test_meshenginesync.cpp
        ${meshkit_SOURCE_DIR}/include/mesh/meshbctype.h
        ${meshkit_SOURCE_DIR}/include/mesh/meshedgebc.h
        ${meshkit_SOURCE_DIR}/include/mesh/inpmeshreader.h
        ${PROJECT_SOURCE_DIR}/include/mesh/meshenginesync.h
        ${meshkit_SOURCE_DIR}/src/mesh/meshbctype.cpp
        ${meshkit_SOURCE_DIR}/src/mesh/inpmeshreader.cpp
        # inpmeshreader/inpmeshwriter parse and emit the per-cell
        # [2D_INFILTRATION*] rows via the mesh::infil*Token helpers.
        ${meshkit_SOURCE_DIR}/include/mesh/meshinfil.h
        ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp
        ${PROJECT_SOURCE_DIR}/src/mesh/meshenginesync.cpp
    )
    target_link_libraries(test_meshenginesync PRIVATE Qt6::Gui openswmm_engine)

    # Save-path perf harness — times mesh read / engine open / mesh push /
    # model write against a large synthetic mesh, in the OPENED-not-INITIALIZED
    # engine state the GUI's saveAs actually runs in. Skips unless
    # SWMM_PROFILE_SAVE_INP names a fixture, so CI is unaffected.
    add_swmmvis_unit_test(test_savepathperf
        test_savepathperf.cpp
        ${meshkit_SOURCE_DIR}/include/mesh/meshbctype.h
        ${meshkit_SOURCE_DIR}/include/mesh/meshedgebc.h
        ${meshkit_SOURCE_DIR}/include/mesh/inpmeshreader.h
        ${PROJECT_SOURCE_DIR}/include/mesh/meshenginesync.h
        ${meshkit_SOURCE_DIR}/src/mesh/meshbctype.cpp
        ${meshkit_SOURCE_DIR}/src/mesh/inpmeshreader.cpp
        # inpmeshreader/inpmeshwriter parse and emit the per-cell
        # [2D_INFILTRATION*] rows via the mesh::infil*Token helpers.
        ${meshkit_SOURCE_DIR}/include/mesh/meshinfil.h
        ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp
        ${PROJECT_SOURCE_DIR}/src/mesh/meshenginesync.cpp
    )
    target_link_libraries(test_savepathperf PRIVATE Qt6::Gui openswmm_engine)
endif()

# Slice BB Phase 8.6.16 — shared model for legend overlay chrome.
# Needs Qt6::Gui for QColor/QFont; no widget dependencies.
# Header listed in sources so AUTOMOC picks up the Q_OBJECT macro.
add_swmmvis_unit_test(test_legendoverlaystyle
    test_legendoverlaystyle.cpp
    ${PROJECT_SOURCE_DIR}/include/render/mapboxstyle.h
    ${PROJECT_SOURCE_DIR}/src/render/mapboxstyle.cpp
    ${PROJECT_SOURCE_DIR}/include/render/legendoverlaystyle.h
    ${PROJECT_SOURCE_DIR}/src/render/legendoverlaystyle.cpp
    ${PROJECT_SOURCE_DIR}/src/render/legenditemtree.cpp
)
target_link_libraries(test_legendoverlaystyle PRIVATE Qt6::Gui)
target_compile_definitions(test_legendoverlaystyle PRIVATE
    LEGEND_STYLES="${PROJECT_SOURCE_DIR}/tests/data/styles")

# Map legend geometry: where the title, headings, symbols and labels go. Fonts need a
# QGuiApplication (offscreen), so this links Qt6::Gui.
add_swmmvis_unit_test(test_legendlayout
    test_legendlayout.cpp
    ${PROJECT_SOURCE_DIR}/include/render/mapboxstyle.h
    ${PROJECT_SOURCE_DIR}/src/render/mapboxstyle.cpp
    ${PROJECT_SOURCE_DIR}/include/render/legendoverlaystyle.h
    ${PROJECT_SOURCE_DIR}/src/render/legendoverlaystyle.cpp
    ${PROJECT_SOURCE_DIR}/src/render/legenditemtree.cpp
    ${PROJECT_SOURCE_DIR}/src/render/legendlayout.cpp
)
target_link_libraries(test_legendlayout PRIVATE Qt6::Gui)

# Slice US.1 — shared classification scheme (UNIFIED_STYLING plan S1).
# Needs Qt6::Gui for QColor; symbolstyle/symbollayer link in for the
# legend-row swatch construction.
add_swmmvis_unit_test(test_classificationscheme
    test_classificationscheme.cpp
    ${PROJECT_SOURCE_DIR}/src/render/classificationscheme.cpp
    ${PROJECT_SOURCE_DIR}/src/render/colorramp.cpp
    ${PROJECT_SOURCE_DIR}/src/render/intervalbinner.cpp
    ${PROJECT_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${PROJECT_SOURCE_DIR}/src/render/symbollayer.cpp
)
target_link_libraries(test_classificationscheme PRIVATE Qt6::Gui)

# Slice US.B3 — shared label painter (UNIFIED_STYLING plan B3). Pure logic
# (scale gating + placement); needs Qt6::Gui for QFont/QColor in LabelConfig.
add_swmmvis_unit_test(test_labelpainter
    test_labelpainter.cpp
    ${PROJECT_SOURCE_DIR}/src/render/labelpainter.cpp
    ${PROJECT_SOURCE_DIR}/src/render/labelconfig.cpp
)
target_link_libraries(test_labelpainter PRIVATE Qt6::Gui)

# Slice BC, Stage 2 — chainage, HGL/EGL, and envelope computation.
add_swmmvis_unit_test(test_profilebuilder
    test_profilebuilder.cpp
    ${PROJECT_SOURCE_DIR}/src/plot/profilebuilder.cpp
)

# Slice BC, Stage 3a — pure-logic adapter (graph build + path materialize).
# Live-model glue (`*FromModel` in profilenetworkadapter_model.cpp) is
# excluded here; integration tests later.
add_swmmvis_unit_test(test_profilenetworkadapter
    test_profilenetworkadapter.cpp
    ${PROJECT_SOURCE_DIR}/src/plot/profilebuilder.cpp
    ${PROJECT_SOURCE_DIR}/src/plot/profilenetworkadapter.cpp
)

# ── Slice BQ Phase 6.7.3 — TimeseriesProvider foundation layer ──────────────
# Four tests covering the shared CSV parser, the MVC model + invariants,
# the QUndoCommand subclasses, and the project-scoped registry.

add_swmmvis_unit_test(test_timeseries_parse
    test_timeseries_parse.cpp
    ${PROJECT_SOURCE_DIR}/src/io/timeseriesparse.cpp
)
# timeseriesparse.cpp includes core/swmmdatetime.h directly (GH #1/#2
# consolidation), which delegates to the engine's datetime C API; link the
# engine so swmm_datetime_* resolve and its include dir is on the path.
if(TARGET openswmm_engine)
    target_link_libraries(test_timeseries_parse PRIVATE openswmm_engine)
endif()

# Multi-column series files (spec §4 task 1) — shared CSV/TSV/.tsf column
# enumeration + single-column reader, plus the pure "path:col" token core
# used by TimeseriesRegistry persistence. Fixtures: data/extcol_*.
# QtCore-only apart from the engine datetime C API (same note as above).
add_swmmvis_unit_test(test_externalcolumnfile
    test_externalcolumnfile.cpp
    ${PROJECT_SOURCE_DIR}/include/ui/util/externalcolumnfile.h
    ${PROJECT_SOURCE_DIR}/include/ui/util/externalcolumnfilecore.h
    ${PROJECT_SOURCE_DIR}/src/ui/util/externalcolumnfile.cpp
    ${PROJECT_SOURCE_DIR}/src/io/timeseriesparse.cpp
)
if(TARGET openswmm_engine)
    target_link_libraries(test_externalcolumnfile PRIVATE openswmm_engine)
endif()

# ── SWMM DateTime consolidation (GH #1, #2) ─────────────────────────────────
# Canonical QDateTime<->SWMM converter (include/core/swmmdatetime.h) parity
# against the engine's native encode/decode. Header-only under test; links the
# engine for the swmm_datetime_* symbols + include path.
add_swmmvis_unit_test(test_swmm_datetime
    test_swmm_datetime.cpp
)
if(TARGET openswmm_engine)
    target_link_libraries(test_swmm_datetime PRIVATE openswmm_engine)
endif()

add_swmmvis_unit_test(test_timeseries_provider
    test_timeseries_provider.cpp
    ${PROJECT_SOURCE_DIR}/include/timeseries/timeseriesprovider.h
    ${PROJECT_SOURCE_DIR}/src/timeseries/timeseriesprovider.cpp
)

add_swmmvis_unit_test(test_timeseries_undocommands
    test_timeseries_undocommands.cpp
    ${PROJECT_SOURCE_DIR}/include/timeseries/timeseriesprovider.h
    ${PROJECT_SOURCE_DIR}/include/timeseries/timeseriesundocommands.h
    ${PROJECT_SOURCE_DIR}/src/timeseries/timeseriesprovider.cpp
    ${PROJECT_SOURCE_DIR}/src/timeseries/timeseriesundocommands.cpp
)
target_link_libraries(test_timeseries_undocommands PRIVATE Qt6::Widgets)

add_swmmvis_unit_test(test_timeseries_registry
    test_timeseries_registry.cpp
    ${PROJECT_SOURCE_DIR}/include/timeseries/timeseriesprovider.h
    ${PROJECT_SOURCE_DIR}/include/timeseries/timeseriesregistry.h
    ${PROJECT_SOURCE_DIR}/src/timeseries/timeseriesprovider.cpp
    ${PROJECT_SOURCE_DIR}/src/timeseries/timeseriesregistry.cpp
)
# TimeseriesRegistry::loadFromEngine pulls in openswmm engine headers + symbols.
if(TARGET openswmm_engine)
    target_link_libraries(test_timeseries_registry PRIVATE openswmm_engine)
endif()

# Rainfall Visualization data model: pure series/stats math + an
# engine-backed gage assembly case (needs the engine like the registry test).
add_swmmvis_unit_test(test_rainfallseriesmodel
    test_rainfallseriesmodel.cpp
    ${PROJECT_SOURCE_DIR}/include/plot/rainfallseriesmodel.h
    ${PROJECT_SOURCE_DIR}/src/plot/rainfallseriesmodel.cpp
)
if(TARGET openswmm_engine)
    target_link_libraries(test_rainfallseriesmodel PRIVATE openswmm_engine)
endif()

add_swmmvis_unit_test(test_timeseries_table_model
    test_timeseries_table_model.cpp
    ${PROJECT_SOURCE_DIR}/include/timeseries/timeseriesprovider.h
    ${PROJECT_SOURCE_DIR}/include/timeseries/timeseriesundocommands.h
    ${PROJECT_SOURCE_DIR}/include/ui/panels/timeseriestablemodel.h
    ${PROJECT_SOURCE_DIR}/src/timeseries/timeseriesprovider.cpp
    ${PROJECT_SOURCE_DIR}/src/timeseries/timeseriesundocommands.cpp
    ${PROJECT_SOURCE_DIR}/src/ui/panels/timeseriestablemodel.cpp
)
target_link_libraries(test_timeseries_table_model PRIVATE Qt6::Widgets)

# ---- GDAL runtime driver probe (honest-filter work; HANDOFF §3.1) ----
# Links only src/io/gdaldrivers.cpp + GDAL — no widget deps.
add_swmmvis_unit_test(test_gdaldrivers
    test_gdaldrivers.cpp
    ${PROJECT_SOURCE_DIR}/src/io/gdaldrivers.cpp
)
find_package(GDAL CONFIG REQUIRED)
target_link_libraries(test_gdaldrivers PRIVATE GDAL::GDAL)

# ---- Sublayer-picker fixtures + enumeration contract (HANDOFF §5 / §3.2) ----
# GDAL-only: provisions tests/output/{multi.gpkg,single_points.shp} and checks
# the exact GDAL enumeration sequence enumerateSublayers() relies on, without
# linking gisvectorlayer.cpp's render closure. Outputs go to a reviewable path.
add_swmmvis_unit_test(test_sublayer_fixtures
    test_sublayer_fixtures.cpp
)
target_link_libraries(test_sublayer_fixtures PRIVATE GDAL::GDAL)
target_compile_definitions(test_sublayer_fixtures
    PRIVATE FIXTURE_OUT_DIR="${PROJECT_SOURCE_DIR}/tests/output")

# ---- Local raster basemap georef helpers (LOCAL_RASTER_BASEMAP plan Phase 2) ----
# World-file parsing + PAM sidecar writes. Links the io helpers + GDAL; needs
# Qt6::Gui for the QImage-generated PNG fixture. Fixtures/outputs land in
# test_artifacts/localraster/ — a reviewable location, not a temp dir
# (CLAUDE.md §4.1).
add_swmmvis_unit_test(test_rastergeoref
    test_rastergeoref.cpp
    ${PROJECT_SOURCE_DIR}/src/io/gdaldrivers.cpp
    ${PROJECT_SOURCE_DIR}/src/io/rastergeoref.cpp
)
target_link_libraries(test_rastergeoref PRIVATE Qt6::Gui GDAL::GDAL)
target_compile_definitions(test_rastergeoref
    PRIVATE RASTERGEOREF_OUT_DIR="${PROJECT_SOURCE_DIR}/test_artifacts/localraster")

# ---- Editable feature layers: geometry value type + OGR bridge ----
# MESH_DIALOG_TABS_AND_FEATURE_LAYERS_PLAN 2026-09-07 §3.1. featuregeometry.cpp
# is a leaf: Qt, OGR geometry, and the ring predicates in meshquadregion.cpp
# (which it delegates to rather than reimplementing). Qt6::Gui supplies
# QPolygonF, which both use.
add_swmmvis_unit_test(test_featuregeometry
    test_featuregeometry.cpp
    ${PROJECT_SOURCE_DIR}/src/feature/featuregeometry.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadregion.cpp
)
target_link_libraries(test_featuregeometry PRIVATE Qt6::Gui GDAL::GDAL)

# ---- Editable feature layers: the GeoPackage read/write store ----
# The repository's first OGR WRITE path, so these tests exercise the driver:
# FID reuse on insert (the stable-id contract behind AddFeatureCommand) and a
# concurrent read-only open seeing flushed writes (what a mesh worker does).
# Artifacts land beside the fixtures — reviewable, not a temp dir (CLAUDE.md §4.1).
# FEATURE_LAYER_ROLES_AND_FIELDS_PLAN 2026-09-30 R2 extends it with column
# defaults, descriptions and value lists, read against the role registry.
add_swmmvis_unit_test(test_featurestore
    test_featurestore.cpp
    ${PROJECT_SOURCE_DIR}/src/feature/featurestore.cpp
    ${PROJECT_SOURCE_DIR}/src/feature/featuretypes.cpp
    ${PROJECT_SOURCE_DIR}/src/feature/featureroles.cpp
    ${PROJECT_SOURCE_DIR}/src/feature/featuregeometry.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadregion.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshbctype.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshbctype.h
)
target_link_libraries(test_featurestore PRIVATE Qt6::Gui GDAL::GDAL)
target_compile_definitions(test_featurestore
    PRIVATE FEATURESTORE_OUT_DIR="${PROJECT_SOURCE_DIR}/tests/unit/data/featurestore_artifacts")

# ---- Feature-layer role registry (FEATURE_LAYER_ROLES_AND_FIELDS_PLAN R1) ----
# Pure data: persisted role tokens, the §4 field tables, the readers' aliases
# and the "Update fields to role…" plan. meshbctype supplies the BC tokens
# (header listed so AUTOMOC sees its Q_OBJECT).
add_swmmvis_unit_test(test_featureroles
    test_featureroles.cpp
    ${PROJECT_SOURCE_DIR}/src/feature/featureroles.cpp
    ${PROJECT_SOURCE_DIR}/src/feature/featuretypes.cpp
    ${PROJECT_SOURCE_DIR}/src/feature/featuregeometry.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadregion.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshbctype.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshbctype.h
)
target_link_libraries(test_featureroles PRIVATE Qt6::Gui GDAL::GDAL)

# ---- Right-click Export: the widget-free writer and the mesh collector ----
# (FEATURE_LAYER_ROLES_AND_FIELDS_PLAN R8, R10). Headless GDAL round trips;
# outputs in tests/output/feature_layer_roles_2026-09-30/ (CLAUDE.md §4.1).
add_swmmvis_unit_test(test_vectorexport
    test_vectorexport.cpp
    ${PROJECT_SOURCE_DIR}/src/io/vectorexport.cpp
    ${PROJECT_SOURCE_DIR}/src/io/gdaldrivers.cpp
    ${PROJECT_SOURCE_DIR}/src/feature/featuretypes.cpp
)
target_link_libraries(test_vectorexport PRIVATE Qt6::Gui GDAL::GDAL)
target_compile_definitions(test_vectorexport PRIVATE
    VECTOREXPORT_OUT_DIR="${PROJECT_SOURCE_DIR}/tests/output/feature_layer_roles_2026-09-30/vectorexport")

add_swmmvis_unit_test(test_meshexport
    test_meshexport.cpp
    ${PROJECT_SOURCE_DIR}/src/io/meshexport.cpp
    ${PROJECT_SOURCE_DIR}/src/io/vectorexport.cpp
    ${PROJECT_SOURCE_DIR}/src/io/gdaldrivers.cpp
    ${PROJECT_SOURCE_DIR}/src/feature/featuretypes.cpp
    ${PROJECT_SOURCE_DIR}/src/feature/featureroles.cpp
    ${PROJECT_SOURCE_DIR}/src/feature/featuregeometry.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadregion.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcellparams.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshbctype.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshbctype.h
)
target_link_libraries(test_meshexport PRIVATE Qt6::Gui GDAL::GDAL)
target_compile_definitions(test_meshexport PRIVATE
    MESHEXPORT_OUT_DIR="${PROJECT_SOURCE_DIR}/tests/output/feature_layer_roles_2026-09-30/meshexport")

# ---- Bundled-example seeder / discovery + curated Bellinge payload guard ----
# QTemporaryDir fixtures for sync/copy/discovery; BELLINGE_EXAMPLE_DIR points
# at the committed payload so curation regressions (result-layer refs creeping
# back into the .oswp, missing files, stray .ovr/.out) fail the suite.
add_swmmvis_unit_test(test_examplesseeder
    test_examplesseeder.cpp
    ${PROJECT_SOURCE_DIR}/src/project/examplesseeder.cpp
)
target_compile_definitions(test_examplesseeder
    PRIVATE BELLINGE_EXAMPLE_DIR="${PROJECT_SOURCE_DIR}/examples/bellinge_2d"
            EXAMPLES_SOURCE_DIR="${PROJECT_SOURCE_DIR}/examples")

# ---- QSG 2D 1M-cell rendering helpers (QSG_2D_1M_RENDERING plan) ----
# All pure Qt-Core helpers extracted from the 2D mesh/results QSG renderers
# so rendering decisions are unit-testable without Qt Quick.

# Phase 1 — per-sync render stats / OPENSWMM_RENDER_PERF logger.
add_swmmvis_unit_test(test_qsg2d_renderstats
    test_qsg2d_renderstats.cpp
    ${PROJECT_SOURCE_DIR}/src/render/qsg2drenderstats.cpp
)

# Phase 2 — dirty-domain separation (header-only) + Phase 7 stale-result
# guard (header-only).
add_swmmvis_unit_test(test_qsg2d_dirtystate
    test_qsg2d_dirtystate.cpp
)

# Shared premultiplied-alpha helper for the QSG renderers (header-only).
add_swmmvis_unit_test(test_qsgpremultiply
    test_qsgpremultiply.cpp
)

# Portable SWMM link geometry plus optional native QSG base/selection checks.
add_executable(test_linkstroke test_linkstroke.cpp)
target_include_directories(test_linkstroke PRIVATE ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(test_linkstroke PRIVATE Qt6::Core Qt6::Gui Qt6::Quick Qt6::Test)
add_test(NAME test_linkstroke COMMAND test_linkstroke)
set_tests_properties(test_linkstroke PROPERTIES LABELS "unit" ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
if(SWMMVIS_TEST_ENV)
    set_tests_properties(test_linkstroke PROPERTIES
        ENVIRONMENT_MODIFICATION "${SWMMVIS_TEST_ENV}")
endif()

# Phase 3 — deterministic LOD policy.
add_swmmvis_unit_test(test_qsg2d_lodpolicy
    test_qsg2d_lodpolicy.cpp
    ${PROJECT_SOURCE_DIR}/src/render/qsg2dlodpolicy.cpp
)

# Phase 4 — render chunk index (batch culling, separate from MeshSpatialGrid).
add_swmmvis_unit_test(test_meshrenderchunkindex
    test_meshrenderchunkindex.cpp
    ${PROJECT_SOURCE_DIR}/src/render/meshrenderchunkindex.cpp
)

# Phase 5 — persistent static geometry buffers (header-only).
add_swmmvis_unit_test(test_meshstaticgeometrybuffers
    test_meshstaticgeometrybuffers.cpp
)

# Phase 7 — async contour worker (pure snapshot function).
# marchingtriangles.h uses QColor (viridis helper) → needs Qt6::Gui, but no
# widgets, so it still runs headlessly.
add_swmmvis_unit_test(test_contourjob
    test_contourjob.cpp
    ${PROJECT_SOURCE_DIR}/src/render/contourjob.cpp
)
target_link_libraries(test_contourjob PRIVATE Qt6::Gui)

# Phase 8 — scalar→ramp normalization/clamp contract (header-only).
add_swmmvis_unit_test(test_scalarramplut
    test_scalarramplut.cpp
)

# FEATURE_LAYER_TO_SWMM_IMPORT — pure planning core (registry schema,
# mapping JSON round-trip, coercion, endpoint/conflict matrix). Qt-Core
# only by design: SourceFeature/ModelSnapshot PODs stand in for OGR
# features and the engine (see importplanning.h).
add_swmmvis_unit_test(test_importplanning
    test_importplanning.cpp
    ${PROJECT_SOURCE_DIR}/src/ui/dialogs/import/importtargetregistry.cpp
    ${PROJECT_SOURCE_DIR}/src/ui/dialogs/import/importmapping.cpp
    ${PROJECT_SOURCE_DIR}/src/ui/dialogs/import/importplanning.cpp
)

# INLET_EDITOR_AND_INLET_JUNCTION_GUI_PLAN phase G5 — the engine contract the
# GUI's inlet-junction commands stand on (split/fuse inverse, usage-row
# round-trip, capture-node rule). Engine-only by necessity: SWMMModelLayer
# cannot be linked headlessly. Fixture and artifacts live in reviewable
# directories rather than a temp dir (CLAUDE.md §4.1).
if(TARGET openswmm_engine)
    add_swmmvis_unit_test(test_inlet_junction_layer
        test_inlet_junction_layer.cpp
    )
    target_link_libraries(test_inlet_junction_layer PRIVATE openswmm_engine)
    target_compile_definitions(test_inlet_junction_layer PRIVATE
        SWMMVIS_INLET_FIXTURE_DIR="${PROJECT_SOURCE_DIR}/tests/data/inlets"
        SWMMVIS_INLET_OUTPUT_DIR="${PROJECT_SOURCE_DIR}/tests/output/inlets")
endif()

# Channel burn-in: which conduits get burned and with what geometry. Needs the
# engine (xsect + transect tables) and Qt6::Gui (xsectsampler's transitive
# includes); the fixture deck covers accept and reject in one pass.
if(TARGET openswmm_engine)
    add_swmmvis_unit_test(test_channelburnselector
        test_channelburnselector.cpp
        ${PROJECT_SOURCE_DIR}/include/mesh/channelburnselector.h
        ${PROJECT_SOURCE_DIR}/src/mesh/channelburnselector.cpp
        ${PROJECT_SOURCE_DIR}/src/mesh/channelburnprofile.cpp
        ${PROJECT_SOURCE_DIR}/src/core/queryparser.cpp
        ${PROJECT_SOURCE_DIR}/src/ui/sectionview/xsectsampler.cpp
    )
    target_link_libraries(test_channelburnselector PRIVATE Qt6::Gui openswmm_engine)
    target_compile_definitions(test_channelburnselector PRIVATE
        SWMMVIS_BURNSEL_FIXTURE_DIR="${PROJECT_SOURCE_DIR}/tests/unit/data"
        SWMMVIS_BURNSEL_OUTPUT_DIR="${PROJECT_SOURCE_DIR}/tests/output/channel_burn")
endif()

# The engine contract behind ConvertNodeTypeCommand — the channel burn's
# junction-to-coupled-outfall conversion (CHANNEL_BURN_IN_PLAN §6). Engine-only
# for the same reason as the two tests below: SWMMModelLayer does not link
# headlessly, so the test drives the calls the command makes.
if(TARGET openswmm_engine)
    add_swmmvis_unit_test(test_channelburn_convert
        test_channelburn_convert.cpp
    )
    target_link_libraries(test_channelburn_convert PRIVATE openswmm_engine)
    target_compile_definitions(test_channelburn_convert PRIVATE
        SWMMVIS_BURNCONV_FIXTURE_DIR="${PROJECT_SOURCE_DIR}/tests/data/inlets"
        SWMMVIS_BURNCONV_OUTPUT_DIR="${PROJECT_SOURCE_DIR}/tests/output/channel_burn")
endif()

# The engine contract behind the plain-junction split tool: make_virtual = 0
# really yields an ordinary junction, the halves conserve length, and the GUI's
# undo (flag virtual, then fuse) is an exact inverse. Engine-only for the same
# reason as the inlet test above.
if(TARGET openswmm_engine)
    add_swmmvis_unit_test(test_junction_split_layer
        test_junction_split_layer.cpp
    )
    target_link_libraries(test_junction_split_layer PRIVATE openswmm_engine)
    target_compile_definitions(test_junction_split_layer PRIVATE
        SWMMVIS_JSPLIT_FIXTURE_DIR="${PROJECT_SOURCE_DIR}/tests/data/inlets"
        SWMMVIS_JSPLIT_OUTPUT_DIR="${PROJECT_SOURCE_DIR}/tests/output/junction_split")
endif()

add_swmmvis_unit_test(test_channelburnmesh
    test_channelburnmesh.cpp
    ${PROJECT_SOURCE_DIR}/src/mesh/channelburnmesh.cpp
    ${PROJECT_SOURCE_DIR}/src/mesh/meshcavity.cpp
    ${PROJECT_SOURCE_DIR}/src/mesh/meshedgebcremap.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcdt.cpp
    ${PROJECT_SOURCE_DIR}/src/mesh/channelburn.cpp
    ${PROJECT_SOURCE_DIR}/src/mesh/channelburnboundary.cpp
    ${PROJECT_SOURCE_DIR}/src/mesh/channelburnnetwork.cpp
    ${PROJECT_SOURCE_DIR}/src/mesh/channelburnlattice.cpp
    ${PROJECT_SOURCE_DIR}/src/mesh/channelburnprofile.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshpatch.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadregion.cpp
    ${PROJECT_SOURCE_DIR}/src/mesh/meshnodemapper.cpp
    ${PROJECT_SOURCE_DIR}/src/mesh/meshautocouple.cpp
    ${PROJECT_SOURCE_DIR}/src/layers/meshspatialgrid.cpp
)
target_link_libraries(test_channelburnmesh PRIVATE Qt6::Gui predicates_lib)

add_swmmvis_unit_test(test_flowparticles
    test_flowparticles.cpp
    ${PROJECT_SOURCE_DIR}/src/render/flowparticlecontroller.cpp
    ${PROJECT_SOURCE_DIR}/include/render/flowparticlecontroller.h
    ${PROJECT_SOURCE_DIR}/src/render/flowparticlefields.cpp
    ${PROJECT_SOURCE_DIR}/src/render/flowparticleribbons.cpp
    ${PROJECT_SOURCE_DIR}/src/render/flowparticles.cpp
    ${PROJECT_SOURCE_DIR}/src/render/flowparticlemesh.cpp
    ${PROJECT_SOURCE_DIR}/src/layers/meshspatialgrid.cpp)
set_target_properties(test_flowparticles PROPERTIES AUTOMOC ON)
target_link_libraries(test_flowparticles PRIVATE Qt6::Gui Qt6::Concurrent)
target_compile_definitions(test_flowparticles PRIVATE
    FLOW_PARTICLE_TEST_OUTPUT="${PROJECT_SOURCE_DIR}/tests/verification/flow_particles")

add_swmmvis_unit_test(test_particletracesolver
    test_particletracesolver.cpp
    ${PROJECT_SOURCE_DIR}/src/output/particletracesolver.cpp
    ${PROJECT_SOURCE_DIR}/src/output/particletracerun.cpp
    ${PROJECT_SOURCE_DIR}/src/render/flowparticlemesh.cpp
    ${PROJECT_SOURCE_DIR}/src/layers/meshspatialgrid.cpp)
set_target_properties(test_particletracesolver PROPERTIES AUTOMOC ON)
target_link_libraries(test_particletracesolver PRIVATE Qt6::Concurrent)
target_compile_definitions(test_particletracesolver PRIVATE
    PARTICLE_TRACE_TEST_OUTPUT="${PROJECT_SOURCE_DIR}/tests/output/particle_trace")

add_swmmvis_unit_test(test_flowparticle_rendering
    test_flowparticle_rendering.cpp
    ${PROJECT_SOURCE_DIR}/src/map/flowparticlenode.cpp
    ${PROJECT_SOURCE_DIR}/src/render/flowparticleribbons.cpp)
set_target_properties(test_flowparticle_rendering PROPERTIES AUTOMOC ON)
target_link_libraries(test_flowparticle_rendering PRIVATE Qt6::Widgets Qt6::Quick)
target_compile_definitions(test_flowparticle_rendering PRIVATE
    FLOW_PARTICLE_TEST_OUTPUT="${PROJECT_SOURCE_DIR}/tests/verification/flow_particles")
qt_add_shaders(test_flowparticle_rendering "flow_particle_rendering_shaders"
    BATCHABLE PREFIX "/" BASE "${PROJECT_SOURCE_DIR}"
    FILES ${PROJECT_SOURCE_DIR}/resources/shaders/flowparticle.vert ${PROJECT_SOURCE_DIR}/resources/shaders/flowparticle.frag)

# Attribute Table scalar ordering and NULL/query behavior, independent of the engine.
add_executable(test_attributevalues test_attributevalues.cpp ${PROJECT_SOURCE_DIR}/src/core/queryparser.cpp)
target_include_directories(test_attributevalues PRIVATE ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(test_attributevalues PRIVATE Qt6::Core Qt6::Gui Qt6::Test)
add_test(NAME test_attributevalues COMMAND test_attributevalues)
set_tests_properties(test_attributevalues PROPERTIES LABELS "unit" ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
if(SWMMVIS_TEST_ENV)
    set_tests_properties(test_attributevalues PROPERTIES ENVIRONMENT_MODIFICATION "${SWMMVIS_TEST_ENV}")
endif()
