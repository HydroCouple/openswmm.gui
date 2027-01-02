#
# tests/gui/CMakeLists.txt — QtTest GUI integration tests
#
# Framework: QtTest (Qt6::Test)
# Default platform: offscreen (set via QT_QPA_PLATFORM env)
#
# CTest label: gui
#

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Test)

set(GUI_TEST_DATA_DIR ${CMAKE_CURRENT_SOURCE_DIR}/data)

# Excel-style copy / paste for editor tables. The editor dialogs that GUI tests
# compile install it on their tables, so it is built once and linked into every
# GUI test instead of being listed at each call site.
add_library(swmmvis_tableclipboard STATIC
    ${CMAKE_SOURCE_DIR}/include/ui/util/tableclipboard.h
    ${CMAKE_SOURCE_DIR}/src/ui/util/tableclipboard.cpp)
set_target_properties(swmmvis_tableclipboard PROPERTIES AUTOMOC ON)
target_include_directories(swmmvis_tableclipboard PUBLIC ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(swmmvis_tableclipboard PUBLIC Qt6::Core Qt6::Gui Qt6::Widgets)

# App sources and libraries that some listed sources need but do not list themselves.
# ARGN is the target's source list.
function(_swmmvis_gui_test_app_extras TARGET)
    if("${CMAKE_SOURCE_DIR}/src/map/mapcanvas.cpp" IN_LIST ARGN)
        target_sources(${TARGET} PRIVATE
            ${CMAKE_SOURCE_DIR}/include/layers/timeserieslayer.h
            ${CMAKE_SOURCE_DIR}/include/ui/panels/timeserieslayerbrowser.h
            ${CMAKE_SOURCE_DIR}/src/layers/timeserieslayer.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/panels/timeserieslayerbrowser.cpp
            ${CMAKE_SOURCE_DIR}/src/timeseries/timeseriesstore.cpp)
        target_link_libraries(${TARGET} PRIVATE GDAL::GDAL Qt6::Concurrent)
    endif()
    # G-08: the runner saves the report's summary tables beside the output.
    if("${CMAKE_SOURCE_DIR}/src/simulation/simulationrunner.cpp" IN_LIST ARGN)
        target_sources(${TARGET} PRIVATE ${CMAKE_SOURCE_DIR}/src/results/summarytables.cpp)
    endif()
    # A-21: ThemeManager reads the system's contrast and motion settings.
    if("${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp" IN_LIST ARGN)
        if(APPLE)
            target_sources(${TARGET} PRIVATE ${CMAKE_SOURCE_DIR}/src/platform/systemaccessibility.mm)
            target_link_libraries(${TARGET} PRIVATE "-framework AppKit")
        else()
            target_sources(${TARGET} PRIVATE ${CMAKE_SOURCE_DIR}/src/platform/systemaccessibility.cpp)
        endif()
        # Interface modernization V2: ThemeManager::apply() installs the chrome stylesheet.
        if(NOT "${CMAKE_SOURCE_DIR}/src/ui/theme/chromestyle.cpp" IN_LIST ARGN)
            target_sources(${TARGET} PRIVATE
                ${CMAKE_SOURCE_DIR}/include/ui/theme/chromestyle.h
                ${CMAKE_SOURCE_DIR}/src/ui/theme/chromestyle.cpp)
        endif()
    endif()
    # G-01: the project window and the project file show the model's labels and backdrop; the
    # main window and the profile plot list and save its profiles.
    set(g01_sources "")
    if("${CMAKE_SOURCE_DIR}/src/swmmvisprojectwindow.cpp" IN_LIST ARGN OR
       "${CMAKE_SOURCE_DIR}/src/project/projectserializer.cpp" IN_LIST ARGN)
        list(APPEND g01_sources src/layers/modellabelslayer.cpp src/layers/modelbackdroplayer.cpp
                                src/project/modelannotations.cpp)
    endif()
    if("${CMAKE_SOURCE_DIR}/src/swmmvis.cpp" IN_LIST ARGN OR
       "${CMAKE_SOURCE_DIR}/src/ui/dialogs/profileplotdialog.cpp" IN_LIST ARGN)
        list(APPEND g01_sources src/project/modelannotations.cpp)
    endif()
    list(REMOVE_DUPLICATES g01_sources)
    foreach(g01_source IN LISTS g01_sources)
        if(NOT "${CMAKE_SOURCE_DIR}/${g01_source}" IN_LIST ARGN)
            target_sources(${TARGET} PRIVATE ${CMAKE_SOURCE_DIR}/${g01_source})
        endif()
    endforeach()
    if("${CMAKE_SOURCE_DIR}/src/swmmvisprojectwindow.cpp" IN_LIST ARGN)
        target_sources(${TARGET} PRIVATE
            ${CMAKE_SOURCE_DIR}/include/plugins/extensionviewaccess.h
            ${CMAKE_SOURCE_DIR}/src/plugins/extensionviewaccess.cpp
            ${CMAKE_SOURCE_DIR}/src/plugins/extensionmodelevents.cpp
            ${CMAKE_SOURCE_DIR}/src/plugins/extensionlayerevents.cpp
            ${CMAKE_SOURCE_DIR}/src/plugins/extensionresultsevents.cpp)
    endif()
    if("${CMAKE_SOURCE_DIR}/src/swmmvis.cpp" IN_LIST ARGN)
        target_sources(${TARGET} PRIVATE
            ${CMAKE_SOURCE_DIR}/src/swmmvisextensions.cpp
            ${CMAKE_SOURCE_DIR}/include/plugins/extensionsharedribbon.h
            ${CMAKE_SOURCE_DIR}/src/plugins/extensionsharedribbon.cpp
            ${CMAKE_SOURCE_DIR}/src/swmmvistimeseries.cpp
            ${CMAKE_SOURCE_DIR}/src/plugins/extensionmodelaccess.cpp
            ${CMAKE_SOURCE_DIR}/src/project/modelsnapshot.cpp
            ${CMAKE_SOURCE_DIR}/src/simulation/modelcheck.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/dialogs/modelcheckdialog.cpp
            ${CMAKE_SOURCE_DIR}/include/ui/dialogs/modelcheckdialog.h
            ${CMAKE_SOURCE_DIR}/src/simulation/hotstartdocument.cpp
            ${CMAKE_SOURCE_DIR}/src/ui/dialogs/hotstartinspectordialog.cpp
            ${CMAKE_SOURCE_DIR}/include/ui/dialogs/hotstartinspectordialog.h
            ${CMAKE_SOURCE_DIR}/src/plugins/extensiontimeseriesaccess.cpp
            ${CMAKE_SOURCE_DIR}/src/plugins/extensionresultsreader.cpp)
        target_link_libraries(${TARGET} PRIVATE openswmmvis_extensions openswmmvis_ai)
    endif()
    if("${CMAKE_SOURCE_DIR}/src/ui/dialogs/aboutdialog.cpp" IN_LIST ARGN)
        target_link_libraries(${TARGET} PRIVATE swmmvis_build_info)
    endif()
endfunction()

# Helper: register a QtTest binary that links against the same sources as the
# main app so it can drive real classes (no .cpp duplication needed because the
# test sources include the .cpp files they exercise directly when small enough,
# or link against compiled .o files via the SWMMVis_obj target if extracted later).
function(add_swmmvis_gui_test TEST_NAME)
    # Extracted meshing sources are linked from the standalone project once.
    # Retain source entries at call sites to document each test's dependency.
    set(test_sources ${ARGN})
    set(uses_meshkit FALSE)
    # A test that lists every app source links the copy compiled once in
    # swmmvis_app_testlib instead of compiling all of them again.
    set(app_args ${ARGN})
    set(uses_app_lib FALSE)
    if(TARGET swmmvis_app_testlib AND "${CMAKE_SOURCE_DIR}/src/swmmvis.cpp" IN_LIST ARGN)
        set(uses_app_lib TRUE)
        foreach(source IN LISTS SWMMVIS_APP_TESTLIB_SOURCES)
            if(NOT "${source}" IN_LIST ARGN)
                set(uses_app_lib FALSE)
                break()
            endif()
        endforeach()
    endif()
    if(uses_app_lib)
        list(REMOVE_ITEM test_sources ${SWMMVIS_APP_TESTLIB_SOURCES})
        list(REMOVE_ITEM app_args ${SWMMVIS_APP_TESTLIB_SOURCES})
    endif()
    foreach(source IN LISTS ARGN)
        string(FIND "${source}" "${meshkit_SOURCE_DIR}/src/" _meshkit_src)
        string(FIND "${source}" "${meshkit_SOURCE_DIR}/include/" _meshkit_include)
        if(_meshkit_src EQUAL 0 OR _meshkit_include EQUAL 0)
            list(REMOVE_ITEM test_sources "${source}")
            set(uses_meshkit TRUE)
        endif()
    endforeach()
    add_executable(${TEST_NAME} ${test_sources})
    if(uses_meshkit)
        target_link_libraries(${TEST_NAME} PRIVATE meshkit::core_qt meshkit::io_qt)
    endif()
    if(uses_app_lib)
        target_link_libraries(${TEST_NAME} PRIVATE swmmvis_app_testlib)
        # Headers that AUTOUIC generated for the app's forms.
        target_include_directories(${TEST_NAME} PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR}/swmmvis_app_testlib_autogen/include)
    endif()
    # Native observation layers participate in every canvas, while samples stay
    # in a bounded disk-backed store independent of the optional Data plugin.
    _swmmvis_gui_test_app_extras(${TEST_NAME} ${app_args})
    set_target_properties(${TEST_NAME} PROPERTIES
        AUTOMOC ON
        AUTORCC ON)
    target_include_directories(${TEST_NAME} PRIVATE
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_SOURCE_DIR}/forms
    )
    target_link_libraries(${TEST_NAME} PRIVATE
        meshkit::runtime
        openswmmvis_extensions
        swmmvis_tableclipboard
        Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test
    )
    # Engine is brought in via add_subdirectory at the root; link target is
    # `openswmm_engine`. HAVE_OPENSWMMENGINE is set globally there too.
    if(TARGET openswmm_engine)
        target_link_libraries(${TEST_NAME} PRIVATE openswmm_engine)
    endif()
    add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})
    # QTEST_FUNCTION_TIMEOUT: if a single test FUNCTION blocks longer than this,
    # QtTest aborts and prints WHICH function hung — turning an opaque 60 s ctest
    # timeout ("test_pattern_editor_dialog ***Timeout") into a named failure
    # ("Test function timed out: someDialog_opens()"). 30 s is 50x the slowest
    # gui test (0.6 s), so it only fires on a genuine hang. Diagnostic for the
    # ~12 chart/widget tests still hanging on Windows for reasons not yet pinned.
    set_tests_properties(${TEST_NAME} PROPERTIES
        LABELS "gui"
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SWMMVIS_GUI_TEST_DATA=${GUI_TEST_DATA_DIR};QTEST_FUNCTION_TIMEOUT=30000")

    # Runtime env: Windows DLL search path + PROJ/GDAL data dirs (see
    # tests/CMakeLists.txt). This is a SEPARATE property from ENVIRONMENT above —
    # ENVIRONMENT_MODIFICATION is applied after it, so the two compose rather than
    # clobber each other (offscreen QPA + data-dir vars both take effect).
    if(SWMMVIS_TEST_ENV)
        set_tests_properties(${TEST_NAME} PROPERTIES
            ENVIRONMENT_MODIFICATION "${SWMMVIS_TEST_ENV}")
    endif()
endfunction()

# ── Self-contained tests (no app linkage required) ──────────────────────────
add_swmmvis_gui_test(test_subcatchmentgeometry test_subcatchmentgeometry.cpp)
target_compile_definitions(test_subcatchmentgeometry PRIVATE
    SUBCATCHMENT_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/subcatchment_multipart")

add_swmmvis_gui_test(test_meshconstraintwidgets
    test_meshconstraintwidgets.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/meshconstraintsourceswidget.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/meshconstraintpreviewwidget.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/meshconstraintsourceswidget.h
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/meshconstraintpreviewwidget.h)
target_link_libraries(test_meshconstraintwidgets PRIVATE meshkit::core_qt)
target_compile_definitions(test_meshconstraintwidgets PRIVATE
    MESH_CONSTRAINT_WIDGET_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/constraint-review-2026-10-29")
add_swmmvis_gui_test(test_meshsettingsdock
    test_meshsettingsdock.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/meshresolutionwidget.cpp)
target_compile_definitions(test_meshsettingsdock PRIVATE
    MESH_SETTINGS_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/meshing_policies_2026-10-29")
add_swmmvis_gui_test(test_meshrunlogwidget
    test_meshrunlogwidget.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/meshrunlogwidget.cpp)
target_compile_definitions(test_meshrunlogwidget PRIVATE
    MESH_RUN_LOG_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/meshing_library_2026-10-29")
add_swmmvis_gui_test(test_lidstates test_lidstates.cpp ${CMAKE_SOURCE_DIR}/src/io/lidstates.cpp)
add_swmmvis_gui_test(test_traceanalysisstore
    test_traceanalysisstore.cpp
    ${CMAKE_SOURCE_DIR}/src/output/tracedata.cpp
    ${CMAKE_SOURCE_DIR}/src/output/traceanalysisstore.cpp)
target_link_libraries(test_traceanalysisstore PRIVATE GDAL::GDAL)
target_compile_definitions(test_traceanalysisstore PRIVATE
    SWMMVIS_TRACE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/workplans/artifacts/flow_trace_2026-10-01/store")

add_swmmvis_gui_test(test_timeseriesstore
    test_timeseriesstore.cpp
    ${CMAKE_SOURCE_DIR}/src/timeseries/timeseriesstore.cpp)
target_link_libraries(test_timeseriesstore PRIVATE GDAL::GDAL)

add_swmmvis_gui_test(test_timeseries_observation_workflow
    test_timeseries_observation_workflow.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/timeseriesrunlayer.h
    ${CMAKE_SOURCE_DIR}/src/plot/timeseriesrunlayer.cpp
    ${CMAKE_SOURCE_DIR}/src/timeseries/timeseriesstore.cpp
    ${CMAKE_SOURCE_DIR}/src/timeseries/timeseriesassignment.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/seriesstatistics.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/resultdescriptor.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/plotattribute.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/speciesattributes.cpp)
target_link_libraries(test_timeseries_observation_workflow PRIVATE GDAL::GDAL)

# These exercise headers/sources that are simple enough to include directly.

add_swmmvis_gui_test(test_dirtytrackingbasic
    test_dirtytrackingbasic.cpp
)

# Results size channel (header-only) + its point/line sublayer-style owners.
add_swmmvis_gui_test(test_sizechannel
    test_sizechannel.cpp
    ${CMAKE_SOURCE_DIR}/include/render/sizechannel.h
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/feature/featuresublayerstyle.h
    ${CMAKE_SOURCE_DIR}/include/render/sublayerstyle.h
    ${CMAKE_SOURCE_DIR}/src/render/labelconfig.cpp
)

# Slice LTR-2026-05-30 — layer-tree category bucketing. Headless: links
# only against the extracted layertreecategories.cpp (no Qt widgets, no
# MapCanvas, no layer object graph). The static_assert that keeps the
# LayerTypeOrdinal mirror in sync with OpenSWMMVisLayer lives in
# layertreepanel.cpp, so any drift fails the main GUI build.
add_swmmvis_gui_test(test_layertreecategories
    test_layertreecategories.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/panels/layertreecategories.cpp
)

# Slice BI Phase 8.13.6.1 + 8.13.6.2 — IFeatureRenderer interface + types,
# plus the four concrete renderer classes (Single, Graduated functional;
# Categorized, RuleBased stubs). Self-contained: pulls in only render/*.cpp
# (no Qt widgets, no GDAL, no engine).
add_swmmvis_gui_test(test_ifeaturerenderer
    test_ifeaturerenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/legendsymbolitem.cpp
    # Slice BB-α — GraduatedRenderer now depends on ColorRamp + IntervalBinner.
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/src/render/intervalbinner.cpp
    # Slice BI Phase 8.13.43-α — SingleSymbol gained DataDefinedScalar.
    ${CMAKE_SOURCE_DIR}/src/render/datadefined.cpp
    # Slice Z (RENDERING_RULE_MODEL_PLAN) — RuleBasedRenderer evaluates
    # filter expressions through ExpressionEvaluator.
    ${CMAKE_SOURCE_DIR}/src/render/expressionevaluator.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/singlesymbolrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/graduatedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/categorizedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/rulebasedrenderer.cpp
    # Gap A1.3 — archetype-seeded renderer factory + the typed specs it
    # uses for prop skeletons; UnclassedColors is a factory product too.
    ${CMAKE_SOURCE_DIR}/src/render/rendererfactory.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/unclassedcolorsrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/markersymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/linesymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/fillsymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/include/render/featureref.h
    ${CMAKE_SOURCE_DIR}/include/render/symbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/symbolstyle.h
    ${CMAKE_SOURCE_DIR}/include/render/legendsymbolitem.h
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/include/render/intervalbinner.h
    ${CMAKE_SOURCE_DIR}/include/render/ifeaturerenderer.h
    ${CMAKE_SOURCE_DIR}/include/render/renderers/singlesymbolrenderer.h
    ${CMAKE_SOURCE_DIR}/include/render/renderers/graduatedrenderer.h
    ${CMAKE_SOURCE_DIR}/include/render/renderers/categorizedrenderer.h
    ${CMAKE_SOURCE_DIR}/include/render/renderers/rulebasedrenderer.h
)

# Gap A1.2 — canonical color prop convention: SymbolProps tolerant reads /
# canonical writes, typed-spec hex tolerance, JSON-boundary rehydration of
# every color-suffixed key (incl. raster grammar keys).
add_swmmvis_gui_test(test_symbolprops_color
    test_symbolprops_color.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/markersymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/linesymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/fillsymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/rastersymbollayers.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/src/render/intervalbinner.cpp
    ${CMAKE_SOURCE_DIR}/include/render/symbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/symbolstyle.h
    ${CMAKE_SOURCE_DIR}/include/render/markersymbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/linesymbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/fillsymbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/rastersymbollayers.h
)

# Slice Z.1 — Rule + RuleList data model (RENDERING_RULE_MODEL_PLAN.md).
# Self-contained: pulls in only the render/*.cpp pieces a Rule needs
# (renderer set + symbol model). No Qt widgets, no engine.
add_swmmvis_gui_test(test_rule
    test_rule.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/legendsymbolitem.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/src/render/intervalbinner.cpp
    ${CMAKE_SOURCE_DIR}/src/render/datadefined.cpp
    # Slice Z — RuleBasedRenderer depends on ExpressionEvaluator.
    ${CMAKE_SOURCE_DIR}/src/render/expressionevaluator.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/singlesymbolrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/graduatedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/categorizedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/rulebasedrenderer.cpp
    # Slice Z.9 — rule.cpp now factories "unclassed".
    ${CMAKE_SOURCE_DIR}/src/render/renderers/unclassedcolorsrenderer.cpp
    # Gap A1.3 — rule.cpp constructs through the archetype-seeded factory.
    ${CMAKE_SOURCE_DIR}/src/render/rendererfactory.cpp
    ${CMAKE_SOURCE_DIR}/src/render/markersymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/linesymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/fillsymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/rule.cpp
    ${CMAKE_SOURCE_DIR}/src/render/rulelist.cpp
    # Slice Z.2 — Rule-as-ILayerStyleSubject adapter.
    # (Rule.rebinPerFrame Z.7 tests live in this same target.)
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/ilayerstylesubject.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/rulestylesubject.cpp
    ${CMAKE_SOURCE_DIR}/include/render/rule.h
    ${CMAKE_SOURCE_DIR}/include/render/rulelist.h
    # SublayerStyle is a QObject — header listed so AUTOMOC emits its
    # staticMetaObject for the qobject_cast in ilayerstylesubject.cpp.
    ${CMAKE_SOURCE_DIR}/include/render/sublayerstyle.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/ilayerstylesubject.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/rulestylesubject.h
)

# ILayerStyleSubject snapshot/restore — the contract LayerStyleDialog's
# Cancel rollback and undo/redo ride on. Pins the QFont round trip that the
# generic QVariant->JSON walk used to drop (LAYER_STYLING_LABELING_PLAN F5).
# SwmmElementSymbolAdapter is header-only, so only the subject .cpp links.
add_swmmvis_gui_test(test_layerstylesubject
    test_layerstylesubject.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/ilayerstylesubject.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/ilayerstylesubject.h
    ${CMAKE_SOURCE_DIR}/include/layers/swmmelementsymboladapter.h
    # SublayerStyle is a QObject — header listed so AUTOMOC emits its
    # staticMetaObject for the qobject_cast in ilayerstylesubject.cpp.
    ${CMAKE_SOURCE_DIR}/include/render/sublayerstyle.h
    # The adapter's markerShape Q_PROPERTY is a Q_ENUM_NS, so the namespace's
    # staticMetaObject has to be emitted (header) and its helpers linked.
    ${CMAKE_SOURCE_DIR}/include/render/markershape.h
    ${CMAKE_SOURCE_DIR}/src/render/markershape.cpp
)

# Selection locator overlay — the screen-space contract (beacon size must not
# track zoom) and the zoom-dependent aggregation. Self-contained: paints into
# a QImage, no canvas or layer stack.
add_swmmvis_gui_test(test_selectionbeacon
    test_selectionbeacon.cpp
    ${CMAKE_SOURCE_DIR}/src/map/selectionbeaconoverlay.cpp
    ${CMAKE_SOURCE_DIR}/include/map/selectionbeaconoverlay.h
)

# Slice Z.4 — MarkerShape + MarkerSymbolLayerSpec tests.
# Self-contained: pulls in the render symbol primitives and the new Z.4
# files. Uses Qt Widgets (QImage / QPainter / QPen / QBrush).
add_swmmvis_gui_test(test_markershape
    test_markershape.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/markershape.cpp
    ${CMAKE_SOURCE_DIR}/src/render/markersymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/include/render/markershape.h
    ${CMAKE_SOURCE_DIR}/include/render/markersymbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/symbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/symbolstyle.h
)

# Slice Z.5 — LineSymbolLayerSpec + arrow draw tests.
add_swmmvis_gui_test(test_linesymbollayer
    test_linesymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/linesymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/include/render/linesymbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/symbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/symbolstyle.h
)

# VS.2 — FillSymbolLayerSpec + fill draw tests (third primitive).
add_swmmvis_gui_test(test_fillsymbollayer
    test_fillsymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/fillsymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/include/render/fillsymbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/symbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/symbolstyle.h
)

# VS.6 — PalettedRasterRenderer (categorical raster) tests.
add_swmmvis_gui_test(test_palettedrasterrenderer
    test_palettedrasterrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/palettedrasterrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/categoricalpalette.cpp
    ${CMAKE_SOURCE_DIR}/src/render/fillsymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/legendsymbolitem.cpp
)

# Slice B.6c — SymbolStyleAdapter tests.
add_swmmvis_gui_test(test_symbolstyleadapter
    test_symbolstyleadapter.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/legendsymbolitem.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/src/render/intervalbinner.cpp
    ${CMAKE_SOURCE_DIR}/src/render/datadefined.cpp
    # Slice Z — RuleBasedRenderer depends on ExpressionEvaluator.
    ${CMAKE_SOURCE_DIR}/src/render/expressionevaluator.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/singlesymbolrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/graduatedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/categorizedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/rulebasedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/unclassedcolorsrenderer.cpp
    # Gap A1.3 — rule.cpp constructs through the archetype-seeded factory.
    ${CMAKE_SOURCE_DIR}/src/render/rendererfactory.cpp
    ${CMAKE_SOURCE_DIR}/src/render/markersymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/linesymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/fillsymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/rule.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyleadapter.cpp
    # symbolstyleadapter.cpp reads MarkerShape via markerShapeFromString;
    # the header carries Q_NAMESPACE so AUTOMOC must see it to generate
    # the namespace staticMetaObject.
    ${CMAKE_SOURCE_DIR}/src/render/markershape.cpp
    ${CMAKE_SOURCE_DIR}/include/render/markershape.h
    ${CMAKE_SOURCE_DIR}/include/render/rule.h
    ${CMAKE_SOURCE_DIR}/include/render/symbolstyleadapter.h
)

# Slice Z.7 — animation bin sampler tests.
# Self-contained: pulls in only IntervalBinner + the new sampler.
add_swmmvis_gui_test(test_binsampler
    test_binsampler.cpp
    ${CMAKE_SOURCE_DIR}/src/render/intervalbinner.cpp
    ${CMAKE_SOURCE_DIR}/src/render/binsampler.cpp
    ${CMAKE_SOURCE_DIR}/include/render/intervalbinner.h
    ${CMAKE_SOURCE_DIR}/include/render/binsampler.h
)

# Issue 4 — 2D profile water-surface bridging. Header-only helper, no .cpp.
add_swmmvis_gui_test(test_meshprofileinterp
    test_meshprofileinterp.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileinterp.h
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofilesampler.h
)

# 2D profile shoreline intercept — the PAINTER half of the premature-truncation
# fix (the helper itself is header-only and pinned by test_meshprofileinterp).
# Needs the widget, so it carries the same link closure as
# test_profileplot_axis_edges below.
add_swmmvis_gui_test(test_meshprofile_shoreline_render
    test_meshprofile_shoreline_render.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofileplotwidget.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileplotwidget.h
    ${CMAKE_SOURCE_DIR}/src/plot/groundwatersectionpainter.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/groundwatersectionpainter.h
    ${CMAKE_SOURCE_DIR}/src/plot/groundwatersectionstyle.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/groundwatersectionstyle.h
    ${CMAKE_SOURCE_DIR}/include/results/sigmacolumnmodel.h
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileplotoptions.h
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileinterp.h
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofilesampler.h
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
)

# 2D profile WSE extrapolation — constant-η fill of no-data corners + vertex-
# scoped dryness (CellSurfaceInterp, shared with SWMM2DResultsLayer). Header-
# only, so the layer's link closure stays out of the test.
add_swmmvis_gui_test(test_profile_wse_extrapolation
    test_profile_wse_extrapolation.cpp
    ${CMAKE_SOURCE_DIR}/include/layers/cellsurfaceinterp.h
)

# GUI-fallback vertex free-surface reconstruction (engine mirror) incl. the
# wetted-contact gate. Header-only, same pattern as cellsurfaceinterp.
add_swmmvis_gui_test(test_vertexdepthreconstruct
    test_vertexdepthreconstruct.cpp
    ${CMAKE_SOURCE_DIR}/include/layers/vertexdepthreconstruct.h
)

add_swmmvis_gui_test(test_cellwatergeometry
    test_cellwatergeometry.cpp
    ${CMAKE_SOURCE_DIR}/include/layers/cellwatergeometry.h
)

# 2D map pooling extrapolation — dry corners of a partially-wet cell carry the
# driving head's signed depth so the marching bands cut the shoreline on the bed
# intercept. Header-only, same pattern as the two above.
add_swmmvis_gui_test(test_map_pooling_extrapolation
    test_map_pooling_extrapolation.cpp
    ${CMAKE_SOURCE_DIR}/include/layers/vertexdepthreconstruct.h
    ${CMAKE_SOURCE_DIR}/include/layers/cellsurfaceinterp.h
)

# Profile plots — endpoint label hit-testing and min/max range-edge edits.
add_swmmvis_gui_test(test_profileplot_axis_edges
    test_profileplot_axis_edges.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/profileplotwidget.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileplotwidget.h
    ${CMAKE_SOURCE_DIR}/src/plot/groundwatersectionpainter.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/groundwatersectionpainter.h
    ${CMAKE_SOURCE_DIR}/src/plot/groundwatersectionstyle.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/groundwatersectionstyle.h
    ${CMAKE_SOURCE_DIR}/include/results/sigmacolumnmodel.h
    ${CMAKE_SOURCE_DIR}/src/plot/profilebuilder.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profilebuilder.h
    ${CMAKE_SOURCE_DIR}/src/plot/profileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileplotoptions.h
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofileplotwidget.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileplotwidget.h
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileplotoptions.h
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileinterp.h
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofilesampler.h
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)

# Review A-01 — the 1D profile's keyboard node cursor and screen-reader interface.
add_swmmvis_gui_test(test_profileplot_keyboard
    test_profileplot_keyboard.cpp
    accessible_checks.h
    ${CMAKE_SOURCE_DIR}/src/plot/profileplotwidget.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileplotwidget.h
    ${CMAKE_SOURCE_DIR}/src/plot/groundwatersectionpainter.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/groundwatersectionpainter.h
    ${CMAKE_SOURCE_DIR}/src/plot/groundwatersectionstyle.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/groundwatersectionstyle.h
    ${CMAKE_SOURCE_DIR}/include/results/sigmacolumnmodel.h
    ${CMAKE_SOURCE_DIR}/src/plot/profilebuilder.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profilebuilder.h
    ${CMAKE_SOURCE_DIR}/src/plot/profileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileplotoptions.h
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/accessibility/customaccessible.h
)

# Profile plots — crown line must stay visible when it coincides with (or
# rises above) the ground rim: conduit crowns bound the y-extent and the
# vertical padding keeps top-edge features off the clip edge / axis frame.
add_swmmvis_gui_test(test_profileplot_crown_visibility
    test_profileplot_crown_visibility.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/profileplotwidget.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileplotwidget.h
    ${CMAKE_SOURCE_DIR}/src/plot/groundwatersectionpainter.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/groundwatersectionpainter.h
    ${CMAKE_SOURCE_DIR}/src/plot/groundwatersectionstyle.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/groundwatersectionstyle.h
    ${CMAKE_SOURCE_DIR}/include/results/sigmacolumnmodel.h
    ${CMAKE_SOURCE_DIR}/src/plot/profilebuilder.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profilebuilder.h
    ${CMAKE_SOURCE_DIR}/src/plot/profileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileplotoptions.h
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofileplotwidget.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileplotwidget.h
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileplotoptions.h
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileinterp.h
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofilesampler.h
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_compile_definitions(test_profileplot_crown_visibility PRIVATE
    SWMMVIS_PCROWN_OUTPUT_DIR="${CMAKE_SOURCE_DIR}/tests/gui/data/profile_crown_out")

# Layer-metadata plan — mesh edge-count identity (2·E = 3·T + B). Value types.
add_swmmvis_gui_test(test_meshedgecount
    test_meshedgecount.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshresult.h
)

# Slice Z.17-files — RuleList .swmm-rule.json I/O tests.
add_swmmvis_gui_test(test_rulelistio
    test_rulelistio.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/legendsymbolitem.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/src/render/intervalbinner.cpp
    ${CMAKE_SOURCE_DIR}/src/render/datadefined.cpp
    # Slice Z — RuleBasedRenderer depends on ExpressionEvaluator.
    ${CMAKE_SOURCE_DIR}/src/render/expressionevaluator.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/singlesymbolrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/graduatedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/categorizedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/rulebasedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/unclassedcolorsrenderer.cpp
    # Gap A1.3 — rule.cpp constructs through the archetype-seeded factory.
    ${CMAKE_SOURCE_DIR}/src/render/rendererfactory.cpp
    ${CMAKE_SOURCE_DIR}/src/render/markersymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/linesymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/fillsymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/rule.cpp
    ${CMAKE_SOURCE_DIR}/src/render/rulelist.cpp
    ${CMAKE_SOURCE_DIR}/src/render/rulelistio.cpp
    ${CMAKE_SOURCE_DIR}/include/render/rule.h
    ${CMAKE_SOURCE_DIR}/include/render/rulelist.h
    ${CMAKE_SOURCE_DIR}/include/render/rulelistio.h
)

# Slice Z.3b — Rule-aware RendererPanelContext + Rule::setRendererById
# tests. Uses Rule + irendererpanel.h (struct definition only) — keeps
# the dep surface small (no SymbologyTab widget, no editor panels).
add_swmmvis_gui_test(test_rendererpanelcontext
    test_rendererpanelcontext.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/legendsymbolitem.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/src/render/intervalbinner.cpp
    ${CMAKE_SOURCE_DIR}/src/render/datadefined.cpp
    # Slice Z — RuleBasedRenderer depends on ExpressionEvaluator.
    ${CMAKE_SOURCE_DIR}/src/render/expressionevaluator.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/singlesymbolrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/graduatedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/categorizedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/rulebasedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/unclassedcolorsrenderer.cpp
    # Gap A1.3 — rule.cpp constructs through the archetype-seeded factory.
    ${CMAKE_SOURCE_DIR}/src/render/rendererfactory.cpp
    ${CMAKE_SOURCE_DIR}/src/render/markersymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/linesymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/fillsymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/rule.cpp
    ${CMAKE_SOURCE_DIR}/include/render/rule.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/irendererpanel.h
)

# Slice Z.13-data — TemporalSpec value type tests.
add_swmmvis_gui_test(test_temporalspec
    test_temporalspec.cpp
    ${CMAKE_SOURCE_DIR}/src/render/temporalspec.cpp
    ${CMAKE_SOURCE_DIR}/include/render/temporalspec.h
)

# Slice Z.14-data — MaskSpec value type tests.
add_swmmvis_gui_test(test_maskspec
    test_maskspec.cpp
    ${CMAKE_SOURCE_DIR}/src/render/maskspec.cpp
    ${CMAKE_SOURCE_DIR}/include/render/maskspec.h
)

# Slice Z.15-data — AuxiliaryStorageSpec value type tests.
add_swmmvis_gui_test(test_auxiliarystoragespec
    test_auxiliarystoragespec.cpp
    ${CMAKE_SOURCE_DIR}/src/render/auxiliarystoragespec.cpp
    ${CMAKE_SOURCE_DIR}/include/render/auxiliarystoragespec.h
)

# Slice Z.16-data — JoinSpec value type tests.
add_swmmvis_gui_test(test_joinspec
    test_joinspec.cpp
    ${CMAKE_SOURCE_DIR}/src/render/joinspec.cpp
    ${CMAKE_SOURCE_DIR}/include/render/joinspec.h
)

# Slice Z.12-data — DiagramSpec value type tests.
add_swmmvis_gui_test(test_diagramspec
    test_diagramspec.cpp
    ${CMAKE_SOURCE_DIR}/src/render/diagramspec.cpp
    ${CMAKE_SOURCE_DIR}/include/render/diagramspec.h
)

# Slice Z.5b — polyline offset tests. Self-contained: only the helper.
add_swmmvis_gui_test(test_polylineoffset
    test_polylineoffset.cpp
    ${CMAKE_SOURCE_DIR}/src/render/polylineoffset.cpp
    ${CMAKE_SOURCE_DIR}/include/render/polylineoffset.h
)

# Slice Z.9 — UnclassedColorsRenderer tests.
add_swmmvis_gui_test(test_unclassedcolorsrenderer
    test_unclassedcolorsrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/legendsymbolitem.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/src/render/intervalbinner.cpp
    ${CMAKE_SOURCE_DIR}/src/render/datadefined.cpp
    # Slice Z — RuleBasedRenderer depends on ExpressionEvaluator.
    ${CMAKE_SOURCE_DIR}/src/render/expressionevaluator.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/singlesymbolrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/graduatedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/categorizedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/rulebasedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/unclassedcolorsrenderer.cpp
    # Gap A1.3 — rule.cpp constructs through the archetype-seeded factory.
    ${CMAKE_SOURCE_DIR}/src/render/rendererfactory.cpp
    ${CMAKE_SOURCE_DIR}/src/render/markersymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/linesymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/fillsymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/rule.cpp
    ${CMAKE_SOURCE_DIR}/include/render/renderers/unclassedcolorsrenderer.h
    ${CMAKE_SOURCE_DIR}/include/render/rule.h
)

# Slice Z.11 — Symbol Levels tests. Self-contained: SymbolLayer +
# SymbolStyle + the new symbollevels helper.
add_swmmvis_gui_test(test_symbollevels
    test_symbollevels.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollevels.cpp
    ${CMAKE_SOURCE_DIR}/include/render/symbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/symbolstyle.h
    ${CMAKE_SOURCE_DIR}/include/render/symbollevels.h
)

# Slice Z.6 — Raster + TIN Symbol Layer spec tests.
# Self-contained: pulls in colorramp + intervalbinner + marker spec from
# earlier slices for the embedded sub-objects.
add_swmmvis_gui_test(test_rastersymbollayers
    test_rastersymbollayers.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/src/render/intervalbinner.cpp
    ${CMAKE_SOURCE_DIR}/src/render/markershape.cpp
    ${CMAKE_SOURCE_DIR}/src/render/markersymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/rastersymbollayers.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/include/render/intervalbinner.h
    ${CMAKE_SOURCE_DIR}/include/render/markershape.h
    ${CMAKE_SOURCE_DIR}/include/render/markersymbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/rastersymbollayers.h
    ${CMAKE_SOURCE_DIR}/include/render/symbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/symbolstyle.h
)

# Slice Z.3 — RuleSymbologyTab widget tests
# (RENDERING_RULE_MODEL_PLAN.md). Uses Qt Widgets; runs offscreen.
add_swmmvis_gui_test(test_rulesymbologytab
    test_rulesymbologytab.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/legendsymbolitem.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/src/render/intervalbinner.cpp
    ${CMAKE_SOURCE_DIR}/src/render/datadefined.cpp
    # Slice Z — RuleBasedRenderer depends on ExpressionEvaluator.
    ${CMAKE_SOURCE_DIR}/src/render/expressionevaluator.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/singlesymbolrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/graduatedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/categorizedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/rulebasedrenderer.cpp
    # Z.9 — rule.cpp now factories "unclassed".
    ${CMAKE_SOURCE_DIR}/src/render/renderers/unclassedcolorsrenderer.cpp
    # Gap A1.3 — rule.cpp constructs through the archetype-seeded factory.
    ${CMAKE_SOURCE_DIR}/src/render/rendererfactory.cpp
    ${CMAKE_SOURCE_DIR}/src/render/markersymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/linesymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/fillsymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/rule.cpp
    ${CMAKE_SOURCE_DIR}/src/render/rulelist.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/irendererpanel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/rulesymbologytab.cpp
    # Iteration 3 — rulesymbologytab buttons render through IconFactory.
    ${CMAKE_SOURCE_DIR}/include/ui/theme/iconfactory.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/iconfactory.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/include/render/rule.h
    ${CMAKE_SOURCE_DIR}/include/render/rulelist.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/rulesymbologytab.h
)
target_link_libraries(test_rulesymbologytab PRIVATE Qt6::Svg)

# Slice BI Phase 8.13.6.7 — IRasterRenderer interface + the
# SingleBandPseudoColorRenderer stub. Self-contained: pulls in only the
# raster renderer .cpp plus the LegendSymbolItem / SymbolStyle / SymbolLayer
# pieces it depends on (no Qt widgets, no GDAL, no engine).
add_swmmvis_gui_test(test_irasterrenderer
    test_irasterrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/legendsymbolitem.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/singlebandpseudocolorrenderer.cpp
    ${CMAKE_SOURCE_DIR}/include/render/symbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/symbolstyle.h
    ${CMAKE_SOURCE_DIR}/include/render/legendsymbolitem.h
    ${CMAKE_SOURCE_DIR}/include/render/irasterrenderer.h
    ${CMAKE_SOURCE_DIR}/include/render/renderers/singlebandpseudocolorrenderer.h
)

# Raster symbology — GraduatedRasterRenderer (ClassificationScheme-driven
# continuous / classified single-band coloring), MultiBandColorRenderer and
# the id→class factory. Self-contained: the same lean scheme + binner + ramp +
# legend/symbol dependency set as test_2d_sublayers, plus the sibling raster
# renderers the factory constructs.
add_swmmvis_gui_test(test_graduatedrasterrenderer
    test_graduatedrasterrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/graduatedrasterrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/multibandcolorrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/palettedrasterrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/singlebandpseudocolorrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/rasterrendererfactory.cpp
    ${CMAKE_SOURCE_DIR}/src/render/classificationscheme.cpp
    ${CMAKE_SOURCE_DIR}/src/render/intervalbinner.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/src/render/categoricalpalette.cpp
    ${CMAKE_SOURCE_DIR}/src/render/fillsymbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/legendsymbolitem.cpp
    ${CMAKE_SOURCE_DIR}/include/render/renderers/graduatedrasterrenderer.h
    ${CMAKE_SOURCE_DIR}/include/render/renderers/multibandcolorrenderer.h
    ${CMAKE_SOURCE_DIR}/include/render/rasterrendererfactory.h
)

# Slice S1 (RENDERING_OUTPUT_SUBLAYERS_PLAN.md) — sublayer foundation:
# ISublayer interface, SublayerStyle property-bag base, SizeUnit enum, and
# screen-pixel helpers (screenpixels.h). Self-contained: links only
# LegendSymbolItem (whose JSON gained a sublayerId field in S1) and its
# SymbolStyle / SymbolLayer dependencies. The ISublayer + SublayerStyle
# subclasses are defined inside the test TU.
add_swmmvis_gui_test(test_sublayer_interface
    test_sublayer_interface.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/legendsymbolitem.cpp
    ${CMAKE_SOURCE_DIR}/include/render/symbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/symbolstyle.h
    ${CMAKE_SOURCE_DIR}/include/render/legendsymbolitem.h
    ${CMAKE_SOURCE_DIR}/include/render/sizeunit.h
    ${CMAKE_SOURCE_DIR}/include/render/screenpixels.h
    ${CMAKE_SOURCE_DIR}/include/render/sublayerstyle.h
    ${CMAKE_SOURCE_DIR}/include/render/isublayer.h
)

# Slice S2.1 (RENDERING_OUTPUT_SUBLAYERS_PLAN.md) — ISublayerHost mixin +
# animation-tick dispatch. Self-contained: pulls in the same lean leaf-test
# dependency set as test_sublayer_interface (LegendSymbolItem + its
# SymbolStyle/SymbolLayer deps); FakeSublayer + FakeHost stubs live inside
# the test TU.
add_swmmvis_gui_test(test_sublayer_host_dispatch
    test_sublayer_host_dispatch.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/legendsymbolitem.cpp
    ${CMAKE_SOURCE_DIR}/include/render/symbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/symbolstyle.h
    ${CMAKE_SOURCE_DIR}/include/render/legendsymbolitem.h
    ${CMAKE_SOURCE_DIR}/include/render/isublayer.h
    ${CMAKE_SOURCE_DIR}/include/render/isublayerhost.h
)

# Slice U-0 — granular per-Category FeatureSublayer + 3 archetype style
# bags (Point / Line / Polygon). Replaces the four legacy per-class tests
# (NodeMarker / ConduitLine / ConduitArrow / SubcatchmentFill) with one
# self-contained suite. Pulls in SWMMModelLayer just for the Category
# enum — the test never instantiates SWMMModelLayer itself.
add_swmmvis_gui_test(test_featuresublayer
    test_featuresublayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/legendsymbolitem.cpp
    ${CMAKE_SOURCE_DIR}/src/render/sublayers/feature/featuresublayer.cpp
    # FeatureSublayerStyle's L-1 label config round-trips through LabelConfig.
    ${CMAKE_SOURCE_DIR}/src/render/labelconfig.cpp
    ${CMAKE_SOURCE_DIR}/include/render/symbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/symbolstyle.h
    ${CMAKE_SOURCE_DIR}/include/render/legendsymbolitem.h
    ${CMAKE_SOURCE_DIR}/include/render/sublayerstyle.h
    ${CMAKE_SOURCE_DIR}/include/render/isublayer.h
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/feature/featuresublayer.h
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/feature/featuresublayerstyle.h
)

# Slice S5 (RENDERING_OUTPUT_SUBLAYERS_PLAN.md) — 2D sublayer classes bundled
# into one self-contained test TU. Same lean leaf-test dependency pattern; the
# .cpp impls link against the same LegendSymbolItem + SymbolStyle dependency
# set as the 1D sublayer tests.
add_swmmvis_gui_test(test_2d_sublayers
    test_2d_sublayers.cpp
    # Sublayer styles classify scalar fields through ClassificationScheme,
    # which serializes its bins via IntervalBinner.
    ${CMAKE_SOURCE_DIR}/src/render/classificationscheme.cpp
    ${CMAKE_SOURCE_DIR}/include/render/classificationscheme.h
    ${CMAKE_SOURCE_DIR}/src/render/intervalbinner.cpp
    ${CMAKE_SOURCE_DIR}/include/render/intervalbinner.h
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/legendsymbolitem.cpp
    # The cell, edge and vertex row styles share the attribute-colored base.
    ${CMAKE_SOURCE_DIR}/src/render/sublayers/attributecoloredstyle.cpp
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/attributecoloredstyle.h
    ${CMAKE_SOURCE_DIR}/src/render/sublayers/meshfillsublayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/sublayers/meshnodesublayer.cpp
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/meshnodesublayer.h
    # MeshFillStyle resolves its attribute through the cell-data catalog.
    ${CMAKE_SOURCE_DIR}/src/render/meshattributes.cpp
    ${CMAKE_SOURCE_DIR}/include/render/meshattributes.h
    ${CMAKE_SOURCE_DIR}/src/render/sublayers/meshedgesublayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/sublayers/velocityvectorsublayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/sublayers/isolinesublayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/sublayers/contourbandsublayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/sublayers/scalarfillsublayer.cpp
    # VelocityVectorStyle::colorForSpeed samples a named RasterColorRamp.
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    # MeshEdgeSublayer labels its BC legend rows with MeshBCTypes::label(),
    # and MeshFillSublayer labels its ramp with cellParamLabel(). Both are
    # leaf translation units (QObject / QCoreApplication only), so the lean
    # link stays lean.
    ${meshkit_SOURCE_DIR}/src/mesh/meshbctype.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshbctype.h
    ${meshkit_SOURCE_DIR}/src/mesh/meshcellparams.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshcellparams.h
    # GG0f — MeshFillSublayer colors cells by infil.* : categorically through
    # CategoricalPalette::byName + mesh::infilMethodLabels(), and per-cell
    # through mesh::resolveInfil / infilSlotForKey.
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshinfil.h
    ${CMAKE_SOURCE_DIR}/src/render/categoricalpalette.cpp
    ${CMAKE_SOURCE_DIR}/include/render/categoricalpalette.h
    ${CMAKE_SOURCE_DIR}/include/render/symbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/symbolstyle.h
    ${CMAKE_SOURCE_DIR}/include/render/legendsymbolitem.h
    ${CMAKE_SOURCE_DIR}/include/render/sublayerstyle.h
    ${CMAKE_SOURCE_DIR}/include/render/isublayer.h
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/meshfillsublayer.h
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/meshedgesublayer.h
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/velocityvectorsublayer.h
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/isolinesublayer.h
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/contourbandsublayer.h
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/scalarfillsublayer.h
    # 3D globe viewer P5.7: the water surface row.
    ${CMAKE_SOURCE_DIR}/src/render/sublayers/watersurfacesublayer.cpp
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/watersurfacesublayer.h
    ${CMAKE_SOURCE_DIR}/src/render/sublayers/groundwatertablesublayer.cpp
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/groundwatertablesublayer.h
)
# D1-a — the property grid surfaces a ClassificationScheme Q_PROPERTY as an
# editable leaf row through QPropertyModel; the test reflects on the model.
target_link_libraries(test_2d_sublayers PRIVATE
    $<$<TARGET_EXISTS:QPropertyModel>:QPropertyModel>)

# Mesh styling restructure — the two sublayers carved out of the mesh
# edge/vertex style bags (BC indicators + coupled-node markers) plus the
# ClassificationScheme embedded-custom-ramp contract. Same lean leaf-test
# dependency pattern as test_2d_sublayers.
add_swmmvis_gui_test(test_meshbc_couplednode_sublayers
    test_meshbc_couplednode_sublayers.cpp
    ${CMAKE_SOURCE_DIR}/src/render/sublayers/meshbcsublayer.cpp
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/meshbcsublayer.h
    ${CMAKE_SOURCE_DIR}/src/render/sublayers/couplednodesublayer.cpp
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/couplednodesublayer.h
    ${CMAKE_SOURCE_DIR}/src/render/classificationscheme.cpp
    ${CMAKE_SOURCE_DIR}/include/render/classificationscheme.h
    ${CMAKE_SOURCE_DIR}/src/render/intervalbinner.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/legendsymbolitem.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshbctype.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshbctype.h
    ${CMAKE_SOURCE_DIR}/include/render/sublayerstyle.h
    ${CMAKE_SOURCE_DIR}/include/render/isublayer.h
)

# test_2dresults_vizfixes.cpp (2D viz refinement, PLAN_2D_VIZ_REFINEMENT.md)
# drives the real SWMM2DResultsLayer, whose link closure is most of the app, so
# it was left unregistered until the full-app test pattern existed. It is now
# registered below alongside the other full-app tests (see
# swmmvis_link_full_app_deps): issue #155 added the coordinate-scale cases
# (declared /crs factor, metric no-op, caller fallback, no-guess default) and
# those pin the layer's placement — nothing else covers them.

# Slice U-0 — the old test_sublayer_persistence test relied on the
# deleted NodeMarkerSublayer; FeatureSublayer JSON round-trip is now
# covered by test_featuresublayer's *_JsonRoundtrip slots above.

add_swmmvis_gui_test(test_unitsystemfacade
    test_unitsystemfacade.cpp
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
)
add_swmmvis_gui_test(test_swmmunits
    test_swmmunits.cpp
    ${CMAKE_SOURCE_DIR}/include/core/swmmunits.h
)

# Slice BM Phase 6.3 — PropertyEditorRegistry framework. Self-contained:
# pulls in only the registry .cpp + the IPropertyEditor interface header.
# The dummy editor lives inside the test TU, so no other GUI code is
# linked in.
add_swmmvis_gui_test(test_propertyeditorregistry
    test_propertyeditorregistry.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/properties/propertyeditorregistry.cpp
    ${CMAKE_SOURCE_DIR}/src/selection/selectionmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/properties/ipropertyeditor.h
    ${CMAKE_SOURCE_DIR}/include/ui/properties/propertyeditorregistry.h
    ${CMAKE_SOURCE_DIR}/include/selection/selectionmanager.h
)

# Slice AT.2 — pins the system-attribute additions (14 PlotAttribute::System*
# enumerators + ObjectRef::Kind::System + SwmmOutRunLayer::variableCodeFor
# mapping to engine SWMM_OUT_SYS_* codes). Self-contained: only links the
# pure mapping code (swmmoutrunlayer_codes.cpp) so it dodges SWMMResultsLayer
# and its GDAL / Qt-Widgets transitive deps. Engine target supplies the
# SWMM_OUT_SYS_* constants via openswmm/engine/openswmm_output.h.
add_swmmvis_gui_test(test_comparisonplot_system_attrs
    test_comparisonplot_system_attrs.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/plotattribute.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/swmmoutrunlayer_codes.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/plotattribute.h
    ${CMAKE_SOURCE_DIR}/include/plot/irunlayer.h
    ${CMAKE_SOURCE_DIR}/include/plot/swmmoutrunlayer.h
)

# Comparison Plot data export — pins the CSV / SWMM .dat text formats and
# the multi-series .dat filename fan-out (plot/seriesdataexport). Engine
# target supplies the swmm_datetime_* symbols used for timestamps.
add_swmmvis_gui_test(test_comparisonplot_export
    test_comparisonplot_export.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/seriesdataexport.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/seriesdataexport.h
)

# Plot Time Series toolbar dialog — pins the shared canonical attribute
# lists (the regression fence for the 4-site enumeration refactor) and the
# PlotVariablePickerDialog's tree/gating/select-all/filter behavior with a
# stub IRunLayer. Engine-free.
add_swmmvis_gui_test(test_plotvariablepickerdialog
    test_plotvariablepickerdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/plotvariablepickerdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/reportseries.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/plotattribute.cpp
    # Y2b-2: species leaves label/unit through the descriptor authorities.
    ${CMAKE_SOURCE_DIR}/src/plot/resultdescriptor.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/speciesattributes.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/plotvariablepickerdialog.h
    ${CMAKE_SOURCE_DIR}/include/plot/plotattribute.h
    ${CMAKE_SOURCE_DIR}/include/plot/irunlayer.h
)

# Iteration 4 — pins PreferencesManager::TwoDDefaults (2D Defaults page):
# compiled-in defaults contract + QSettings round-trip + change signal.
add_swmmvis_gui_test(test_twod_defaults_prefs
    test_twod_defaults_prefs.cpp
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    # PreferencesManager custom color-ramp persistence references RasterColorRamp.
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
)

# Object-creation defaults bundle — pins the signed-off defaults table and
# the independent US/SI persistence (see
# workplans/OBJECT_CREATION_DEFAULTS_PLAN_2026-08-03.md).
add_swmmvis_gui_test(test_object_defaults_prefs
    test_object_defaults_prefs.cpp
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
)

# Slice AT.2 — pins InteractiveChartView's public API (mode round-trip,
# modeChanged signal, resetZoom, right-click context-menu signal, cursor
# reflection). Self-contained: only links the widget .cpp; needs Qt6::Charts
# for QChart / QChartView.
add_swmmvis_gui_test(test_comparisonplot_toolbar
    test_comparisonplot_toolbar.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/interactivechartview.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/interactivechartview.h
    # A-01: the screen-reader interface every QChartView gets.
    ${CMAKE_SOURCE_DIR}/src/ui/accessibility/chartaccessible.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/accessibility/customaccessible.h
    # InteractiveChartView formats axis labels via PreferencesManager + NumberFormat.
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    # PreferencesManager custom color-ramp persistence references RasterColorRamp.
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    # Issue #11 — UtcTimeAxis: referenced by ChartProperties, ChartAxisFormatController,
    # InteractiveChartView and TimeseriesEditChartView.
    ${CMAKE_SOURCE_DIR}/src/plot/utctimeaxis.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/utctimeaxis.h
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
)
target_link_libraries(test_comparisonplot_toolbar PRIVATE Qt6::Charts)

# Slice BQ Phase 6.7.3.5 — TimeseriesEditChartView smoke tests
# (provider → chart refresh, selection mgmt, edit-mode toggle, external-
# mode read-only guard). Links the interactive base class + the timeseries
# foundation layer.
add_swmmvis_gui_test(test_timeseries_edit_chart_view
    test_timeseries_edit_chart_view.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/interactivechartview.h
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/timeserieseditchartview.h
    ${CMAKE_SOURCE_DIR}/include/timeseries/timeseriesprovider.h
    ${CMAKE_SOURCE_DIR}/include/timeseries/timeseriesundocommands.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/interactivechartview.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/timeserieseditchartview.cpp
    ${CMAKE_SOURCE_DIR}/src/timeseries/timeseriesprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/timeseries/timeseriesundocommands.cpp
    # Axis labels go through PreferencesManager + NumberFormat.
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    # PreferencesManager custom color-ramp persistence references RasterColorRamp.
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    # TimeseriesEditChartView's context menu opens ChartAxisFormatController.
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/chartaxisformatcontroller.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/axisnumberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/chartaxisformatcontroller.h
    # ChartAxisFormatController opens the shared ChartPropertiesDialog over a ChartProperties.
    ${CMAKE_SOURCE_DIR}/src/plot/chartproperties.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/chartproperties.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/chartpropertiesdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/delegates/numberformatpropertydelegate.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/delegates/numberformatpropertydelegate.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/chartpropertiesdialog.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    # Issue #11 — UtcTimeAxis: referenced by ChartProperties, ChartAxisFormatController,
    # InteractiveChartView and TimeseriesEditChartView.
    ${CMAKE_SOURCE_DIR}/src/plot/utctimeaxis.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/utctimeaxis.h
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
)
target_link_libraries(test_timeseries_edit_chart_view PRIVATE Qt6::Charts
    # chartpropertiesdialog.cpp (pulled in via ChartAxisFormatController) uses QPropertyModel.
    $<$<TARGET_EXISTS:QPropertyModel>:QPropertyModel>)

# Slice BQ Phase 6.7.3.3 — TimeseriesEditorDialog shell smoke tests
# (dialog assembles grid + chart + toolbar; edits propagate both ways via
# the shared TimeseriesProvider; undo round-trips).
add_swmmvis_gui_test(test_timeseries_editor_dialog
    test_timeseries_editor_dialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/timeserieseditordialog.h
    ${CMAKE_SOURCE_DIR}/include/ui/panels/timeseriestablemodel.h
    ${CMAKE_SOURCE_DIR}/include/ui/panels/timeserieslistmodel.h
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/interactivechartview.h
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/timeserieseditchartview.h
    ${CMAKE_SOURCE_DIR}/include/timeseries/timeseriesprovider.h
    ${CMAKE_SOURCE_DIR}/include/timeseries/timeseriesregistry.h
    ${CMAKE_SOURCE_DIR}/include/timeseries/timeseriesundocommands.h
    ${CMAKE_SOURCE_DIR}/include/io/timeseriesparse.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/timeserieseditordialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/editors/dataobjectdraftsession.h
    ${CMAKE_SOURCE_DIR}/src/ui/editors/dataobjectdraftsession.cpp
    ${CMAKE_SOURCE_DIR}/src/core/swmmidentifier.cpp
    # Grid time column edits through DateTimeDelegate (MM/dd/yyyy HH:mm).
    ${CMAKE_SOURCE_DIR}/include/ui/delegates/datetimedelegate.h
    ${CMAKE_SOURCE_DIR}/src/ui/delegates/datetimedelegate.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/iconfactory.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/iconfactory.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/panels/timeseriestablemodel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/panels/timeserieslistmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/interactivechartview.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/timeserieseditchartview.cpp
    ${CMAKE_SOURCE_DIR}/src/timeseries/timeseriesprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/timeseries/timeseriesregistry.cpp
    ${CMAKE_SOURCE_DIR}/src/timeseries/timeseriesundocommands.cpp
    ${CMAKE_SOURCE_DIR}/src/io/timeseriesparse.cpp
    # Shared external-column-file util (CSV/TSV/TSF headers + column read).
    ${CMAKE_SOURCE_DIR}/include/ui/util/externalcolumnfile.h
    ${CMAKE_SOURCE_DIR}/src/ui/util/externalcolumnfile.cpp
    # Axis labels: PreferencesManager + NumberFormat; geometry persistence:
    # DialogLayoutPersistence (applyAlwaysOnTopPolicy / save+restoreDialogLayout).
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    # PreferencesManager custom color-ramp persistence references RasterColorRamp.
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    # TimeseriesEditorDialog/EditChartView open ChartAxisFormatController.
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/chartaxisformatcontroller.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/axisnumberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/chartaxisformatcontroller.h
    # ChartAxisFormatController opens the shared ChartPropertiesDialog over a ChartProperties.
    ${CMAKE_SOURCE_DIR}/src/plot/chartproperties.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/chartproperties.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/chartpropertiesdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/delegates/numberformatpropertydelegate.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/delegates/numberformatpropertydelegate.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/chartpropertiesdialog.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    # Issue #11 — UtcTimeAxis: referenced by ChartProperties, ChartAxisFormatController,
    # InteractiveChartView and TimeseriesEditChartView.
    ${CMAKE_SOURCE_DIR}/src/plot/utctimeaxis.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/utctimeaxis.h
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/dialoglayoutpersistence.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/dialoglayoutpersistence.h
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_link_libraries(test_timeseries_editor_dialog PRIVATE Qt6::Charts Qt6::Svg
    # chartpropertiesdialog.cpp (pulled in via ChartAxisFormatController) uses QPropertyModel.
    $<$<TARGET_EXISTS:QPropertyModel>:QPropertyModel>)

# Slice BM.0-Add-New (2026-05-24) — pins the createNew factory contract that
# ObjectBrowserPanel's Add-New dispatch relies on after NewDataObjectDialog
# removal (create-card validation, mode transition, source-mode propagation,
# chart-view setProvider rebind).
add_swmmvis_gui_test(test_objectbrowser_add_new_dispatch
    test_objectbrowser_add_new_dispatch.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/timeserieseditordialog.h
    ${CMAKE_SOURCE_DIR}/include/ui/panels/timeseriestablemodel.h
    ${CMAKE_SOURCE_DIR}/include/ui/panels/timeserieslistmodel.h
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/interactivechartview.h
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/timeserieseditchartview.h
    ${CMAKE_SOURCE_DIR}/include/timeseries/timeseriesprovider.h
    ${CMAKE_SOURCE_DIR}/include/timeseries/timeseriesregistry.h
    ${CMAKE_SOURCE_DIR}/include/timeseries/timeseriesundocommands.h
    ${CMAKE_SOURCE_DIR}/include/io/timeseriesparse.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/timeserieseditordialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/editors/dataobjectdraftsession.h
    ${CMAKE_SOURCE_DIR}/src/ui/editors/dataobjectdraftsession.cpp
    ${CMAKE_SOURCE_DIR}/src/core/swmmidentifier.cpp
    # Grid time column edits through DateTimeDelegate (MM/dd/yyyy HH:mm).
    ${CMAKE_SOURCE_DIR}/include/ui/delegates/datetimedelegate.h
    ${CMAKE_SOURCE_DIR}/src/ui/delegates/datetimedelegate.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/iconfactory.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/iconfactory.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/panels/timeseriestablemodel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/panels/timeserieslistmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/interactivechartview.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/timeserieseditchartview.cpp
    ${CMAKE_SOURCE_DIR}/src/timeseries/timeseriesprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/timeseries/timeseriesregistry.cpp
    ${CMAKE_SOURCE_DIR}/src/timeseries/timeseriesundocommands.cpp
    ${CMAKE_SOURCE_DIR}/src/io/timeseriesparse.cpp
    # Shared external-column-file util (CSV/TSV/TSF headers + column read).
    ${CMAKE_SOURCE_DIR}/include/ui/util/externalcolumnfile.h
    ${CMAKE_SOURCE_DIR}/src/ui/util/externalcolumnfile.cpp
    # Same TimeseriesEditorDialog transitive deps as test_timeseries_editor_dialog.
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    # PreferencesManager custom color-ramp persistence references RasterColorRamp.
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    # TimeseriesEditorDialog/EditChartView open ChartAxisFormatController.
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/chartaxisformatcontroller.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/axisnumberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/chartaxisformatcontroller.h
    # ChartAxisFormatController opens the shared ChartPropertiesDialog over a ChartProperties.
    ${CMAKE_SOURCE_DIR}/src/plot/chartproperties.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/chartproperties.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/chartpropertiesdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/delegates/numberformatpropertydelegate.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/delegates/numberformatpropertydelegate.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/chartpropertiesdialog.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    # Issue #11 — UtcTimeAxis: referenced by ChartProperties, ChartAxisFormatController,
    # InteractiveChartView and TimeseriesEditChartView.
    ${CMAKE_SOURCE_DIR}/src/plot/utctimeaxis.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/utctimeaxis.h
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/dialoglayoutpersistence.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/dialoglayoutpersistence.h
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_link_libraries(test_objectbrowser_add_new_dispatch PRIVATE Qt6::Charts Qt6::Svg
    # chartpropertiesdialog.cpp (pulled in via ChartAxisFormatController) uses QPropertyModel.
    $<$<TARGET_EXISTS:QPropertyModel>:QPropertyModel>)

# Slice BQ Phase 6.7.2 — PatternEditorDialog + PatternProvider + PatternRegistry
# + PatternFactorTableModel coverage. Self-contained: pulls in only the
# pattern foundation + dialog sources + Qt6::Charts (for the bar-chart pane).
# Iteration 4 — treatment-expression editing stack (highlighter vocab
# drift-guard, completer, engine-backed validation, cell delegate).
add_swmmvis_gui_test(test_treatment_expression_editor
    test_treatment_expression_editor.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/treatmentexpressionedit.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/treatmentexpressionedit.cpp
)

# AQUIFER_GROUNDWATER_EXCHANGE G4 — [GWF] expression editor (engine vocabulary,
# completer, engine-backed validation).
add_swmmvis_gui_test(test_gwfexpressionedit
    test_gwfexpressionedit.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/gwfexpressionedit.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/gwfexpressionedit.cpp
)

# AQUIFER_GROUNDWATER_EXCHANGE G4 — GroundwaterExchangeDialog round-trip
# against tests/gui/data/gw_exchange_fixture.inp. The dialog reaches the
# layer only via QMetaObject::invokeMethod, so no SWMMModelLayer link.
add_swmmvis_gui_test(test_groundwaterexchangedialog
    test_groundwaterexchangedialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/groundwaterexchangedialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/groundwaterexchangedialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/gwfexpressionedit.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/gwfexpressionedit.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/properties/groundwatersummary.h
    ${CMAKE_SOURCE_DIR}/src/ui/properties/groundwatersummary.cpp
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
)

# AQUIFER_GROUNDWATER_EXCHANGE G5 — node-side groundwater source list, a pure
# engine query (peer of test_vjsourcesummary).
add_swmmvis_gui_test(test_gwsourcesummary
    test_gwsourcesummary.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/gwsourcesummary.cpp
    ${CMAKE_SOURCE_DIR}/include/layers/gwsourcesummary.h
)

# Iteration 4 — SubcatchCompoundEditDialog: editable coverage matrix +
# initial-loadings page ([LOADINGS]).
add_swmmvis_gui_test(test_subcatch_coverage_loadings
    test_subcatch_coverage_loadings.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/subcatchcompoundeditdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/subcatchcompoundeditdialog.cpp
)

# Iteration 4 — the unified Land Use editor (tabbed detail, engine-bound
# Buildup/Washoff grids, impact-aware delete, engine-backed rename).
# Registered below with the shared model/Undo dependencies.

# AQUIFER_GROUNDWATER_EXCHANGE G2 — the rebuilt Aquifer editor (grouped form,
# evap-pattern combo, soft validation, live two-zone diagram, impact-aware
# delete).
add_swmmvis_gui_test(test_aquifer_editor_dialog
    test_aquifer_editor_dialog.cpp
    # Link stubs for the layer-backed "…" pattern picker path (never taken
    # without a layer): SWMMModelLayer::ensurePatternRegistry,
    # PatternEditorDialog::pickPattern.
    test_aquifer_editor_dialog_stubs.cpp
    ${CMAKE_SOURCE_DIR}/include/aquifer/aquiferprovider.h
    ${CMAKE_SOURCE_DIR}/include/aquifer/aquiferregistry.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/aquifereditordialog.h
    ${CMAKE_SOURCE_DIR}/include/ui/models/aquiferlistmodel.h
    ${CMAKE_SOURCE_DIR}/src/aquifer/aquiferprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/aquifer/aquiferregistry.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/aquifereditordialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/editors/dataobjectdraftsession.h
    ${CMAKE_SOURCE_DIR}/src/ui/editors/dataobjectdraftsession.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/editors/paramsdraftedit.h
    ${CMAKE_SOURCE_DIR}/src/core/swmmidentifier.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/models/aquiferlistmodel.cpp
    # qobject_cast<PatternRegistry*> needs the pattern metaobjects.
    ${CMAKE_SOURCE_DIR}/include/pattern/patternprovider.h
    ${CMAKE_SOURCE_DIR}/include/pattern/patternregistry.h
    ${CMAKE_SOURCE_DIR}/src/pattern/patternprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/pattern/patternregistry.cpp
    # Third pane: the two-zone diagram.
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/aquiferdiagram.h
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectiondiagram.h
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectionpreviewwidget.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/aquiferdiagram.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiondiagram.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectionpreviewwidget.cpp
    # Unit suffixes.
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    # Dialog buttons go through IconFactory (themed SVG icons).
    ${CMAKE_SOURCE_DIR}/include/ui/theme/iconfactory.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/iconfactory.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_link_libraries(test_aquifer_editor_dialog PRIVATE Qt6::Svg)

add_swmmvis_gui_test(test_pattern_editor_dialog
    test_pattern_editor_dialog.cpp
    ${CMAKE_SOURCE_DIR}/include/pattern/patternprovider.h
    ${CMAKE_SOURCE_DIR}/include/pattern/patternregistry.h
    ${CMAKE_SOURCE_DIR}/include/ui/panels/patternfactortablemodel.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/patterneditordialog.h
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/interactivechartview.h
    ${CMAKE_SOURCE_DIR}/src/pattern/patternprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/pattern/patternregistry.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/panels/patternfactortablemodel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/patterneditordialog.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/axisnumberformat.cpp
    # Apply / Revert footer and session (Phase 5 of the Apply/Revert plan).
    ${CMAKE_SOURCE_DIR}/include/ui/editors/dataobjectdraftsession.h
    ${CMAKE_SOURCE_DIR}/src/ui/editors/dataobjectdraftsession.cpp
    ${CMAKE_SOURCE_DIR}/src/core/swmmidentifier.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/iconfactory.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/iconfactory.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/interactivechartview.cpp
    # PatternEditorDialog hosts a PatternEditChartView (complete type needed for
    # chartView()->grab() in the test, and its impl for linking; it pushes
    # pattern undo commands and formats axes via PreferencesManager + NumberFormat).
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/patterneditchartview.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/patterneditchartview.h
    ${CMAKE_SOURCE_DIR}/src/pattern/patternundocommands.cpp
    ${CMAKE_SOURCE_DIR}/include/pattern/patternundocommands.h
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    # PreferencesManager custom color-ramp persistence references RasterColorRamp.
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    # PatternEditorDialog opens ChartAxisFormatController for "Chart Properties...".
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/chartaxisformatcontroller.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/chartaxisformatcontroller.h
    # ChartAxisFormatController opens the shared ChartPropertiesDialog over a ChartProperties.
    ${CMAKE_SOURCE_DIR}/src/plot/chartproperties.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/chartproperties.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/chartpropertiesdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/delegates/numberformatpropertydelegate.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/delegates/numberformatpropertydelegate.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/chartpropertiesdialog.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    # Issue #11 — UtcTimeAxis: referenced by ChartProperties, ChartAxisFormatController,
    # InteractiveChartView and TimeseriesEditChartView.
    ${CMAKE_SOURCE_DIR}/src/plot/utctimeaxis.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/utctimeaxis.h
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
)
target_link_libraries(test_pattern_editor_dialog PRIVATE Qt6::Charts Qt6::Svg
    # chartpropertiesdialog.cpp (pulled in via ChartAxisFormatController) uses QPropertyModel.
    $<$<TARGET_EXISTS:QPropertyModel>:QPropertyModel>)

# Slice BQ Phase 6.7.4 — TransectEditorDialog + TransectProvider +
# TransectRegistry + TransectListModel + TransectStationTableModel +
# TransectChartView + TransectPropertyBag coverage. Self-contained — pulls
# in only the transect foundation + dialog sources + Qt6::Charts.
add_swmmvis_gui_test(test_transect_editor_dialog
    test_transect_editor_dialog.cpp
    ${CMAKE_SOURCE_DIR}/include/transect/transectprovider.h
    ${CMAKE_SOURCE_DIR}/include/transect/transectregistry.h
    ${CMAKE_SOURCE_DIR}/include/transect/transectundocommands.h
    ${CMAKE_SOURCE_DIR}/include/ui/models/transectlistmodel.h
    ${CMAKE_SOURCE_DIR}/include/ui/models/transectstationtablemodel.h
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/transectchartview.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/transectpropertybag.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/transecteditordialog.h
    ${CMAKE_SOURCE_DIR}/src/transect/transectprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/transect/transectregistry.cpp
    ${CMAKE_SOURCE_DIR}/src/transect/transectundocommands.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/models/transectlistmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/models/transectstationtablemodel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/transectchartview.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/axisnumberformat.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/transectpropertybag.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/transecteditordialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/delegates/numberformatpropertydelegate.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/delegates/numberformatpropertydelegate.h
    ${CMAKE_SOURCE_DIR}/include/ui/editors/dataobjectdraftsession.h
    ${CMAKE_SOURCE_DIR}/src/ui/editors/dataobjectdraftsession.cpp
    ${CMAKE_SOURCE_DIR}/src/core/swmmidentifier.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/iconfactory.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/iconfactory.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    # Chart axis labels via PreferencesManager + NumberFormat.
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    # PreferencesManager custom color-ramp persistence references RasterColorRamp.
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
)
target_link_libraries(test_transect_editor_dialog PRIVATE Qt6::Svg
    Qt6::Charts
    # transecteditordialog.cpp uses QPropertyModel for the chart-properties
    # dialog and the middle-pane property tree (see lines 17, 359, 650).
    $<$<TARGET_EXISTS:QPropertyModel>:QPropertyModel>
)

# Inlets plan Phase G2 (workplans/
# INLET_EDITOR_AND_INLET_JUNCTION_GUI_PLAN_2026-09-05.md) — InletProvider +
# InletRegistry (engine round-trip for every type) + the undo commands +
# InletPropertyBag's group-visibility table + InletSceneBuilder's callout
# counts. Deliberately excludes InletEditorDialog: that TU reaches into
# SWMMModelLayer / CurveEditorDialog and would pull the whole app in.
add_swmmvis_gui_test(test_inlet_editor
    test_inlet_editor.cpp
    ${CMAKE_SOURCE_DIR}/include/inlet/inletprovider.h
    ${CMAKE_SOURCE_DIR}/include/inlet/inletregistry.h
    ${CMAKE_SOURCE_DIR}/include/inlet/inletundocommands.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/inletpropertybag.h
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/inletdrawingview.h
    ${CMAKE_SOURCE_DIR}/src/inlet/inletprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/inlet/inletregistry.cpp
    ${CMAKE_SOURCE_DIR}/src/inlet/inletundocommands.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/inletpropertybag.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/inletdrawingview.cpp
    # The bag's labels and the drawing's callouts carry the project's unit
    # suffixes, which come from the UnitSystem facade.
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
)

# Slice BQ Phase 6.7.3.8 — TimeseriesRegistry::loadFromEngine round-trips a
# BUILDING-state engine with two Tseries (point values + times). Links the
# engine target (via add_swmmvis_gui_test helper) to drive swmm_engine_new
# / swmm_timeseries_add / swmm_table_add_point against real impl code.
add_swmmvis_gui_test(test_timeseries_registry_engine
    test_timeseries_registry_engine.cpp
    ${CMAKE_SOURCE_DIR}/include/timeseries/timeseriesprovider.h
    ${CMAKE_SOURCE_DIR}/include/timeseries/timeseriesregistry.h
    ${CMAKE_SOURCE_DIR}/src/timeseries/timeseriesprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/timeseries/timeseriesregistry.cpp
)

# Perf-plan Phase A3 — the transect/curve registries' remove() deletes the
# ENGINE copy too (the timeseries twin rides test_timeseries_registry_engine).
add_swmmvis_gui_test(test_dataobject_engine_delete
    test_dataobject_engine_delete.cpp
    ${CMAKE_SOURCE_DIR}/include/transect/transectprovider.h
    ${CMAKE_SOURCE_DIR}/include/transect/transectregistry.h
    ${CMAKE_SOURCE_DIR}/src/transect/transectprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/transect/transectregistry.cpp
    ${CMAKE_SOURCE_DIR}/include/curve/curveprovider.h
    ${CMAKE_SOURCE_DIR}/include/curve/curveregistry.h
    ${CMAKE_SOURCE_DIR}/src/curve/curveprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/curve/curveregistry.cpp
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
)

# Issue #15 Phase 2 — the section geometry editor's model: provider (engine-computed
# section, validation), undo commands, vertex table model, and the XPOLYGON curve
# registry against a real engine (fixture and written model under data/section_geometry/).
add_swmmvis_gui_test(test_section_geometry
    test_section_geometry.cpp
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectiongeometryprovider.h
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectiongeometryregistry.h
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectionconversion.h
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectiongeometryundocommands.h
    ${CMAKE_SOURCE_DIR}/include/ui/models/sectionvertextablemodel.h
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectiongeometryprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectiongeometryregistry.cpp
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectionconversion.cpp
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectiongeometryundocommands.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/models/sectionvertextablemodel.cpp
)

# Issue #15 Phase 6c — a POLYGON boundary read from and written to CSV and DXF (fixture
# data/section_geometry/boundary_polylines.dxf; written files under tests/output/section_boundary_io).
add_swmmvis_gui_test(test_section_boundary_io
    test_section_boundary_io.cpp
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectionboundaryio.h
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectiongeometryprovider.h
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectionboundaryio.cpp
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectiongeometryprovider.cpp
)
target_compile_definitions(test_section_boundary_io PRIVATE
    SECTION_BOUNDARY_IO_OUT="${CMAKE_SOURCE_DIR}/tests/output/section_boundary_io")

# Issue #19 — a section boundary read from the line and polygon features of a GIS file (fixtures
# data/section_geometry/cut_lines.geojson and section_shapes.geojson; sections.gpkg and written
# files under tests/output/section_boundary_gis).
add_swmmvis_gui_test(test_section_boundary_gis
    test_section_boundary_gis.cpp
    section_gis_fixture.h
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectionboundarygis.h
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectionconversion.h
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectiongeometryprovider.h
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectionboundarygis.cpp
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectionconversion.cpp
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectiongeometryprovider.cpp
)
target_link_libraries(test_section_boundary_gis PRIVATE GDAL::GDAL)
target_compile_definitions(test_section_boundary_gis PRIVATE
    SECTION_BOUNDARY_GIS_OUT="${CMAKE_SOURCE_DIR}/tests/output/section_boundary_gis")

# Issue #15 Phase 3 — the section geometry editor's canvas (handles, snapping, drags,
# insert, keys) and depth scrubber, driven by synthetic mouse and key events; rendered
# PNGs go to tests/output/section_geometry_canvas for review.
add_swmmvis_gui_test(test_section_geometry_canvas
    test_section_geometry_canvas.cpp
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectiongeometryprovider.h
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectiongeometryundocommands.h
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectiondiagram.h
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectiongeometrysnap.h
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectiongeometrycanvas.h
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectiondepthscrubber.h
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectiongeometryprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectiongeometryundocommands.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiondiagram.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiongeometrysnap.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiongeometrycanvas.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiondepthscrubber.cpp
    # Phase 5d-1: a parametric shape drawn from the engine's outline.
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/parametricsection.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/parametricsection.cpp
    # Phase 5d-1c: its dimension handles.
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/xsectdimensionhandles.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/xsectdimensionhandles.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/xsectsampler.h
    # Phase 5d-2a: the boundary the canvas edits, whatever it is drawn from.
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectionpoints.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectionpoints.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/xsectsampler.cpp
    # Phase 4: the theme's error color for a boundary the engine refuses.
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_compile_definitions(test_section_geometry_canvas PRIVATE
    SECTION_CANVAS_OUT="${CMAKE_SOURCE_DIR}/tests/output/section_geometry_canvas")

# Issue #15 Phase 5d-2b — a transect's stations as the boundary the canvas edits, checked against
# the engine's own transect section, and the station table's edits as undo steps.
add_swmmvis_gui_test(test_transect_points
    test_transect_points.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/transectpoints.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/transectpoints.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectionpoints.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectionpoints.cpp
    ${CMAKE_SOURCE_DIR}/include/transect/transectprovider.h
    ${CMAKE_SOURCE_DIR}/include/transect/transectregistry.h
    ${CMAKE_SOURCE_DIR}/include/transect/transectundocommands.h
    ${CMAKE_SOURCE_DIR}/src/transect/transectprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/transect/transectregistry.cpp
    ${CMAKE_SOURCE_DIR}/src/transect/transectundocommands.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/models/transectstationtablemodel.h
    ${CMAKE_SOURCE_DIR}/src/ui/models/transectstationtablemodel.cpp
    ${CMAKE_SOURCE_DIR}/src/core/swmmidentifier.cpp
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectiongeometryprovider.h
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectiongeometryundocommands.h
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectiongeometryprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectiongeometryundocommands.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectiongeometrycanvas.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiongeometrycanvas.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectiondiagram.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiondiagram.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectiongeometrysnap.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiongeometrysnap.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/parametricsection.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/parametricsection.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/xsectdimensionhandles.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/xsectdimensionhandles.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/xsectsampler.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/xsectsampler.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)

# Issue #15 Phase 5d-2c — a SHAPE curve's points as the boundary the canvas edits, checked against
# the engine's own CUSTOM section.
add_swmmvis_gui_test(test_shape_points
    test_shape_points.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/shapepoints.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/shapepoints.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectionpoints.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectionpoints.cpp
    ${CMAKE_SOURCE_DIR}/include/curve/curveprovider.h
    ${CMAKE_SOURCE_DIR}/include/curve/curveundocommands.h
    ${CMAKE_SOURCE_DIR}/src/curve/curveprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/curve/curveundocommands.cpp
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectiongeometryprovider.h
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectiongeometryundocommands.h
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectiongeometryprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectiongeometryundocommands.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectiongeometrycanvas.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiongeometrycanvas.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectiondiagram.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiondiagram.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectiongeometrysnap.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiongeometrysnap.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/parametricsection.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/parametricsection.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/xsectdimensionhandles.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/xsectdimensionhandles.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/xsectsampler.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/xsectsampler.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)

# Issue #15 Phase 5d-2d — a street as the section geometry canvas draws it, a handle on
# each of its dimensions, checked against the engine's own street section; a render with
# the pointer on a handle goes to tests/output/street_section for review.
add_swmmvis_gui_test(test_street_section
    test_street_section.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/streetsection.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/streetsection.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectionpoints.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectionpoints.cpp
    ${CMAKE_SOURCE_DIR}/include/street/streetprovider.h
    ${CMAKE_SOURCE_DIR}/src/street/streetprovider.cpp
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectiongeometryprovider.h
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectiongeometryundocommands.h
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectiongeometryprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectiongeometryundocommands.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectiongeometrycanvas.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiongeometrycanvas.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectiondiagram.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiondiagram.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectiongeometrysnap.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiongeometrysnap.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/parametricsection.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/parametricsection.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/xsectdimensionhandles.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/xsectdimensionhandles.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/xsectsampler.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/xsectsampler.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_compile_definitions(test_street_section PRIVATE
    STREET_SECTION_OUT="${CMAKE_SOURCE_DIR}/tests/output/street_section")

# Issue #15 Phase 4 — the section geometry editor's hydraulic properties chart and
# status strip, compared with the engine's numbers; rendered PNGs go to
# tests/output/section_geometry_views for review.
add_swmmvis_gui_test(test_section_geometry_views
    test_section_geometry_views.cpp
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectiongeometryprovider.h
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectiongeometryprovider.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectionstatusstrip.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectionstatusstrip.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/sectionpropertieschartview.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/sectionpropertieschartview.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/interactivechartview.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/interactivechartview.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/accessibility/chartaccessible.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/accessibility/customaccessible.h
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
    ${CMAKE_SOURCE_DIR}/src/plot/utctimeaxis.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/utctimeaxis.h
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_link_libraries(test_section_geometry_views PRIVATE Qt6::Charts)
target_compile_definitions(test_section_geometry_views PRIVATE
    SECTION_VIEWS_OUT="${CMAKE_SOURCE_DIR}/tests/output/section_geometry_views")

# SWMM DateTime Consolidation Phase 1 (workplans/
# SWMM_DATETIME_CONSOLIDATION_PLAN_2026-07-10.md) — golden round-trip for
# the time-series minute-truncation fix (GH #1) against a real fixture
# opened through the engine. Same link set as test_timeseries_registry_engine
# above, since it drives the same TimeseriesRegistry/TimeseriesProvider code.
add_swmmvis_gui_test(test_timeseries_datetime_roundtrip
    test_timeseries_datetime_roundtrip.cpp
    ${CMAKE_SOURCE_DIR}/include/timeseries/timeseriesprovider.h
    ${CMAKE_SOURCE_DIR}/include/timeseries/timeseriesregistry.h
    ${CMAKE_SOURCE_DIR}/src/timeseries/timeseriesprovider.cpp
    ${CMAKE_SOURCE_DIR}/src/timeseries/timeseriesregistry.cpp
)

# Phase 1 of docs/USER_FLAGS_UI_PLAN_2026-06-03.md — UserFlagsModel
# define/undefine/value round-trips against a real engine handle, signal
# emission, and [USER_FLAGS]/[USER_FLAG_VALUES] INP persistence (the
# round-trip .inp is written to the gui-test data dir for review).
add_swmmvis_gui_test(test_userflagsmodel
    test_userflagsmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/models/userflagsmodel.h
    ${CMAKE_SOURCE_DIR}/src/ui/models/userflagsmodel.cpp
)

# Phase 2 of docs/USER_FLAGS_UI_PLAN_2026-06-03.md — UserFlagsDialog staged
# commit: add / remove (value cascade), description-only redefine keeps
# values, type change clears them, empty/duplicate-name validation.
add_swmmvis_gui_test(test_userflagsdialog
    test_userflagsdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/models/userflagsmodel.h
    ${CMAKE_SOURCE_DIR}/src/ui/models/userflagsmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/userflagsdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/userflagsdialog.cpp
)

# Phase 4 of docs/USER_FLAGS_UI_PLAN_2026-06-03.md — per-object
# UserFlagValuesDialog: staged set/clear by type, engine rejection of
# mistyped values, and userFlagsSummaryFor() cell summaries.
add_swmmvis_gui_test(test_userflagvaluesdialog
    test_userflagvaluesdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/models/userflagsmodel.h
    ${CMAKE_SOURCE_DIR}/src/ui/models/userflagsmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/userflagvaluesdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/userflagvaluesdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/properties/userflagseditref.h
    ${CMAKE_SOURCE_DIR}/src/ui/properties/userflagseditref.cpp
)

# Phase 5 of docs/USER_FLAGS_UI_PLAN_2026-06-03.md — full INP round-trip
# from data/userflags_fixture.inp: mixed-case names, quoted strings,
# negative integers, %g reals; edit → save → reopen fidelity. Output INP
# (userflags_phase5_out.inp) stays in data/ for review.
add_swmmvis_gui_test(test_userflags_roundtrip
    test_userflags_roundtrip.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/models/userflagsmodel.h
    ${CMAKE_SOURCE_DIR}/src/ui/models/userflagsmodel.cpp
)

# Slice AT.2 — pins the recursion-guarded X-axis linking idiom used in
# ComparisonPlotDialog::wireXAxisSync. Self-contained: in-test XAxisSyncBus
# mirrors the dialog's pattern; no dialog code needed. Needs Qt6::Charts
# for the UtcTimeAxis (issue #11) the dialog rows use.
add_swmmvis_gui_test(test_comparisonplot_xaxis_link
    test_comparisonplot_xaxis_link.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/utctimeaxis.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/utctimeaxis.h
)
target_link_libraries(test_comparisonplot_xaxis_link PRIVATE Qt6::Charts)

# Issue #11 — UtcTimeAxis renders tick labels in UTC whatever the process
# zone. Runs under a non-UTC, DST-observing TZ so the "labels equal the UTC
# run's" assertion is not vacuous on a UTC machine (Qt honors $TZ on Unix).
add_swmmvis_gui_test(test_utctimeaxis
    test_utctimeaxis.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/utctimeaxis.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/utctimeaxis.h
)
target_link_libraries(test_utctimeaxis PRIVATE Qt6::Charts)
set_property(TEST test_utctimeaxis APPEND PROPERTY
    ENVIRONMENT_MODIFICATION "TZ=set:America/Denver")

# Tutorial bug report (2026-10-17) / issue #11 — the Simulation Status panel's
# date editor must not convert UTC-labeled simulation times to local time.
# Runs at UTC+9, the reporter's offset.
add_swmmvis_gui_test(test_simtime_display
    test_simtime_display.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/delegates/datetimedelegate.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/delegates/datetimedelegate.h
)
set_property(TEST test_simtime_display APPEND PROPERTY
    ENVIRONMENT_MODIFICATION "TZ=set:Asia/Tokyo")

# Slice AT.3 — pins RangeSliderWidget invariants.
add_swmmvis_gui_test(test_comparisonplot_rangeslider
    test_comparisonplot_rangeslider.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/rangeslider.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/rangeslider.h
)

# Issue 1 — pins CursorWindowSlider invariants (single-thumb animation scrubber
# with a non-interactive look-back window band; replaced the two-thumb slider).
add_swmmvis_gui_test(test_cursorwindowslider
    test_cursorwindowslider.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/cursorwindowslider.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/cursorwindowslider.h
)

# Slice AT.3 — pins ChartProperties wrapper semantics.
add_swmmvis_gui_test(test_comparisonplot_chartproperties
    test_comparisonplot_chartproperties.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/chartproperties.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/axisnumberformat.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/chartpropertiesdialog.cpp
    # Number format rows: format combo, decimals spin box, editable printf combo.
    ${CMAKE_SOURCE_DIR}/src/ui/delegates/numberformatpropertydelegate.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/delegates/numberformatpropertydelegate.h
    ${CMAKE_SOURCE_DIR}/include/plot/chartproperties.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/chartpropertiesdialog.h
    # The 1D and 2D profile options carry the same number-format rows.
    ${CMAKE_SOURCE_DIR}/src/plot/profileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileplotoptions.h
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileplotoptions.h
    # ChartProperties reads axis defaults from PreferencesManager + NumberFormat.
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    # PreferencesManager custom color-ramp persistence references RasterColorRamp.
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    # Issue #11 — UtcTimeAxis: referenced by ChartProperties, ChartAxisFormatController,
    # InteractiveChartView and TimeseriesEditChartView.
    ${CMAKE_SOURCE_DIR}/src/plot/utctimeaxis.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/utctimeaxis.h
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
)
target_link_libraries(test_comparisonplot_chartproperties PRIVATE
    Qt6::Charts
    $<$<TARGET_EXISTS:QPropertyModel>:QPropertyModel>)

# Pins the QObject wrapper for SeriesStyle (Q_PROPERTY surface, signal
# semantics, JSON round-trip, applySeriesStyle effects on a QLineSeries).
add_swmmvis_gui_test(test_seriesstyleobject
    test_seriesstyleobject.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/seriesstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/seriesstyleobject.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/seriesstyleeditor.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/seriesstyle.h
    ${CMAKE_SOURCE_DIR}/include/plot/seriesstyleobject.h
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/seriesstyleeditor.h
    ${CMAKE_SOURCE_DIR}/src/ui/delegates/numberformatpropertydelegate.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/delegates/numberformatpropertydelegate.h
    # SeriesStyle label formatting uses NumberFormat::printfSpec().
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
)
target_link_libraries(test_seriesstyleobject PRIVATE
    Qt6::Charts
    $<$<TARGET_EXISTS:QPropertyModel>:QPropertyModel>)

# Slice AT.3 — pins computeStatistics() pure-function behavior.
add_swmmvis_gui_test(test_comparisonplot_statstab
    test_comparisonplot_statstab.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/seriesstatistics.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/seriesstatistics.h
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
)

# COMPARISON_PLOT_1V1_AND_TREE_PLAN Phase 2 — pins the 1v1 scatter pairing
# walk (pairSamplesNearest) + the per-attribute-row pairing recipe so every
# chart row produces baseline↔comparison pairs (second-row regression).
add_swmmvis_gui_test(test_comparisonplot_scatter
    test_comparisonplot_scatter.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/seriespairing.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/comparisonplotmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/reportseries.cpp
    # Y2b-2: deriveRows_ labels species rows through the descriptor
    # authorities (unitLabel), so the model now needs these TUs.
    ${CMAKE_SOURCE_DIR}/src/plot/resultdescriptor.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/speciesattributes.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/seriesstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/plotattribute.cpp
    # seriesstyle.cpp formats point labels via NumberFormat::printfSpec().
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
    ${CMAKE_SOURCE_DIR}/include/plot/seriespairing.h
    ${CMAKE_SOURCE_DIR}/include/plot/comparisonplotmodel.h
    ${CMAKE_SOURCE_DIR}/include/plot/irunlayer.h
)
# seriesstyle.cpp includes <QScatterSeries> (Qt6::Charts).
target_link_libraries(test_comparisonplot_scatter PRIVATE Qt6::Charts)

# COMPARISON_PLOT_1V1_AND_TREE_PLAN Phase 5 — pins the ComparisonPair
# surface (addPair validation, remove/clear, reindexing on series/run
# removal, pairsChanged emission).
add_swmmvis_gui_test(test_comparisonplot_pairs
    test_comparisonplot_pairs.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/comparisonplotmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/reportseries.cpp
    # Y2b-2: deriveRows_ labels species rows through the descriptor
    # authorities (unitLabel), so the model now needs these TUs.
    ${CMAKE_SOURCE_DIR}/src/plot/resultdescriptor.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/speciesattributes.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/seriesstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/plotattribute.cpp
    # seriesstyle.cpp formats point labels via NumberFormat::printfSpec().
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
    ${CMAKE_SOURCE_DIR}/include/plot/comparisonplotmodel.h
    ${CMAKE_SOURCE_DIR}/include/plot/irunlayer.h
)

# Y2b-2 (amendment D-Y4) — species series: name-keyed code resolution
# (swmmoutrunlayer_codes statics, reorder-proof), per-species chart rows,
# descriptor dispatch in resolveSeries, and same-descriptor 1v1 pairs.
add_swmmvis_gui_test(test_speciesplotting
    test_speciesplotting.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/comparisonplotmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/reportseries.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/seriesstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/plotattribute.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/swmmoutrunlayer_codes.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/resultdescriptor.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/speciesattributes.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/comparisonplotmodel.h
    ${CMAKE_SOURCE_DIR}/include/plot/resultdescriptor.h
    ${CMAKE_SOURCE_DIR}/include/plot/swmmoutrunlayer.h
    ${CMAKE_SOURCE_DIR}/include/plot/irunlayer.h
    # Y2b-3: the .oswp token round-trip gate drives the (header-only)
    # style through toJson/fromJson. The base class header rides along so
    # AUTOMOC anchors its metaobject/typeinfo.
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/feature/featuresublayerstyle.h
    ${CMAKE_SOURCE_DIR}/include/render/sublayerstyle.h
    ${CMAKE_SOURCE_DIR}/src/render/labelconfig.cpp
)
target_link_libraries(test_speciesplotting PRIVATE Qt6::Charts)
# seriesstyle.cpp includes <QScatterSeries> (Qt6::Charts).
target_link_libraries(test_comparisonplot_pairs PRIVATE Qt6::Charts)

# Slice AT.3 — pins the model surface that the series-tree checkbox + context
# menu drives (updateStyle / removeSeries / Plot-This-Only loop).
add_swmmvis_gui_test(test_comparisonplot_seriestree
    test_comparisonplot_seriestree.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/comparisonplotmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/reportseries.cpp
    # Y2b-2: deriveRows_ labels species rows through the descriptor
    # authorities (unitLabel), so the model now needs these TUs.
    ${CMAKE_SOURCE_DIR}/src/plot/resultdescriptor.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/speciesattributes.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/seriesstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/plotattribute.cpp
    # seriesstyle.cpp formats point labels via NumberFormat::printfSpec().
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
    ${CMAKE_SOURCE_DIR}/include/plot/comparisonplotmodel.h
    ${CMAKE_SOURCE_DIR}/include/plot/seriesstyle.h
    ${CMAKE_SOURCE_DIR}/include/plot/plotattribute.h
    ${CMAKE_SOURCE_DIR}/include/plot/irunlayer.h
)
# seriesstyle.cpp includes <QScatterSeries>, which lives in Qt6::Charts;
# without this link the include is unresolved on MSVC.
target_link_libraries(test_comparisonplot_seriestree PRIVATE Qt6::Charts)

# Slice CX (Phase CX.1) — INP-as-source-of-truth hydration contract.
# Exercises §M.1 trigger 1 (project open) / trigger 2 (tab activation) /
# trigger 3 (external mutation) for FLOW_UNITS via UnitSystem + the engine
# ABI. Links openswmm_engine through the helper above so swmm_options_get /
# _set round-trip against a real engine handle.
add_swmmvis_gui_test(test_options_hydration_contract
    test_options_hydration_contract.cpp
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/include/ui/swmmvis_hydration_audit.h
)

# Y2a — dynamic water-quality species as themeable attributes (GUI plan
# D-G1). The helpers live in their own TU so this test can link them:
# SWMMResultsLayer itself cannot be linked into a test (the same closure
# problem recorded at the test_simulationoptionsdialog block below), so the
# logic that can carry a defect was placed where a test can reach it.
add_swmmvis_gui_test(test_species_attributes
    test_species_attributes.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/speciesattributes.cpp
    ${CMAKE_SOURCE_DIR}/include/layers/speciesattributes.h
)

# Y2b-1 (amendment D-Y4) — ResultDescriptor + the kind-keyed descriptor
# list. The list builder is a free function in its own TU (the Y2a
# extraction precedent) so this test reaches it without SWMMResultsLayer;
# plotattribute.cpp and speciesattributes.cpp supply the label/unit
# authorities it delegates to.
add_swmmvis_gui_test(test_resultdescriptor
    test_resultdescriptor.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/resultdescriptor.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/plotattribute.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/speciesattributes.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/resultdescriptor.h
)

# Y3 — the Water Age Sources editor. Instantiated against a synthetic
# BUILDING engine, exactly like test_climatologydialog: the dialog is
# dependency-light (Qt Widgets + the swmm_water_age_* engine ABI only), so
# its WIRING has an automated observer — the hole Y1's options page could
# not close.
add_swmmvis_gui_test(test_wateragesourcesdialog
    test_wateragesourcesdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/wateragesourcesdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/wateragesourcesdialog.cpp
)

# G4g — the Heat Configuration editor. Same dependency-light contract:
# Qt Widgets + the swmm_heat_* engine ABI, driven against a synthetic
# BUILDING engine, so the dialog's wiring has an automated observer.
add_swmmvis_gui_test(test_heatconfigdialog
    test_heatconfigdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/heatconfigdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/heatconfigdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/initialbedqualitydialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/initialbedqualitydialog.cpp
)

# G-A1 — the per-element Initial Quality editor. Same dependency-light
# contract as the water-age dialog above: Qt Widgets + the
# swmm_init_quality_* engine ABI, driven against a synthetic BUILDING
# engine, so the dialog's wiring has an automated observer.
add_swmmvis_gui_test(test_initialqualitydialog
    test_initialqualitydialog.cpp
    inheritededitor_linkstub.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/initialqualitydialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/initialqualitydialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/properties/initialqualityeditbutton.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/properties/initialqualityeditbutton.h
    ${CMAKE_SOURCE_DIR}/src/ui/properties/initialqualityeditref.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/properties/initialqualityeditref.h
)

add_swmmvis_gui_test(test_initialbedqualitydialog
    test_initialbedqualitydialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/initialbedqualitydialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/initialbedqualitydialog.cpp
)

# Phase 33 — pollutant editor precision and owner-lifetime contract.
add_swmmvis_gui_test(test_pollutanteditordialog
    test_pollutanteditordialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/pollutanteditordialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/pollutanteditordialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/editors/dataobjectdraftsession.h
    ${CMAKE_SOURCE_DIR}/src/ui/editors/dataobjectdraftsession.cpp
    ${CMAKE_SOURCE_DIR}/src/core/swmmidentifier.cpp
    ${CMAKE_SOURCE_DIR}/include/pollutant/pollutantprovider.h
    ${CMAKE_SOURCE_DIR}/src/pollutant/pollutantprovider.cpp
    ${CMAKE_SOURCE_DIR}/include/pollutant/pollutantregistry.h
    ${CMAKE_SOURCE_DIR}/src/pollutant/pollutantregistry.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/models/pollutantlistmodel.h
    ${CMAKE_SOURCE_DIR}/src/ui/models/pollutantlistmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/theme/iconfactory.cpp
)
target_link_libraries(test_pollutanteditordialog PRIVATE Qt6::Svg)

# G-B2/G-C1 — the Reaction System editor (structured tabs + raw text tab),
# driven against a synthetic BUILDING engine through the swmm_reaction_* /
# swmm_process_component_* ABI.
add_swmmvis_gui_test(test_reactionsystemeditor
    test_reactionsystemeditor.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/reactionsystemeditordialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/reactionsystemeditordialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/reactionexpressionedit.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/reactionexpressionedit.cpp
    ${CMAKE_SOURCE_DIR}/include/assignment/groundwaterreactionlaws.h
    ${CMAKE_SOURCE_DIR}/src/assignment/groundwaterreactionlaws.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/panels/groundwaterpanelwidgets.h
    ${CMAKE_SOURCE_DIR}/src/ui/panels/groundwaterpanelwidgets.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/overlaychrome.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/speciesattributes.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_link_libraries(test_reactionsystemeditor PRIVATE Qt6::Svg)

# The reaction-expression editing stack itself (completer vocabulary, the
# drift guard against the engine grammar, the validation signal). The plan
# asked for this alongside test_treatment_expression_editor and it was never
# written, so the widget shipped unobserved.
add_swmmvis_gui_test(test_reaction_expression_editor
    test_reaction_expression_editor.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/reactionexpressionedit.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/reactionexpressionedit.cpp
)

# Pins the [2D_OPTIONS] VFR-closure ABI (CELL_CLOSURE / FACE_RECONSTRUCTION /
# VFR_MIN_WET_FRAC) that SimulationOptionsDialog's new closure controls persist
# through swmm_options_*_ext + swmm_model_write. Engine-ABI only (no dialog).
add_swmmvis_gui_test(test_2d_vfr_options_contract
    test_2d_vfr_options_contract.cpp
)

# Full disk round-trip for the [OPTIONS] keys whose broken C-API surface made
# Simulation Options dialog edits revert on reload (MINIMUM_STEP missing from
# swmm_options_get/set, LAT/SYS_FLOW_TOL fraction-vs-percent double
# conversion, RULE_STEP > 24 h clamping). Engine-ABI only (no dialog).
add_swmmvis_gui_test(test_simoptions_persistence_contract
    test_simoptions_persistence_contract.cpp
)

# Slice DA.1 — pins the engine ABI surface that
# `SWMMModelLayer::dataObjectCount` / `dataObjectNameAt` rely on for the
# Control Rules and Unit Hydrographs Object Browser sections. Validates
# `swmm_control_get_id` (DA-ENG-02) and
# `swmm_hydrograph_group_count` / `swmm_hydrograph_group_id` (DA-ENG-01)
# and the GUI's sentinel mapping for malformed rules.
add_swmmvis_gui_test(test_dataobjectnaming
    test_dataobjectnaming.cpp
)

# TODO(Slice Z follow-up) — three tests below are temporarily disabled.
# They predate the Rule Model refactor and rely on hand-rolled stub
# bodies for SWMMModelLayer/OpenSWMMVisLayer virtuals + Q_PROPERTY
# accessors. The new Rule Model adds ruleList(), TemporalSpec/MaskSpec/
# JoinSpec/AuxStorageSpec/DiagramSpec properties on the base layer, plus
# SpatialReferenceSystem became a richer Q_PROPERTY surface — the stub
# block would need ~50 more one-liners to satisfy MOC vtable + comparator
# generation. Right move is to rewrite these tests against a small static
# lib in a follow-up slice; for now they're skipped so the build is
# clean.
#
# add_swmmvis_gui_test(test_hydrograph_models   test_hydrograph_models.cpp …)
# add_swmmvis_gui_test(test_control_rule_models test_control_rule_models.cpp …)
# add_swmmvis_gui_test(test_rules_editor_dialog test_rules_editor_dialog.cpp …)

add_swmmvis_gui_test(test_rule_rain_syntax
    test_rule_rain_syntax.cpp
    ${CMAKE_SOURCE_DIR}/src/controls/rulesyntaxhighlighter.cpp
    ${CMAKE_SOURCE_DIR}/include/controls/rulesyntaxhighlighter.h
)

# Slice DA.2 — non-spatial property-adapter round-trip tests
# Exercises the rich-coverage adapters (Pollutant, LandUse, RainGage)
# against a real engine handle. The thin adapters (Aquifer, Snowpack,
# LIDControl, Transect, Hydrograph, Street, Inlet, ControlRule,
# Curve, TimeSeries, Pattern) are exercised by test_dataobjectnaming
# for name / count / group enumeration.
# Slice BM.0-Add-New (2026-05-24) — `NewDataObjectDialog` + the
# panel-side `addNewDataObject` wrapper were removed. The Add-New
# dispatch path is covered by `test_objectbrowser_add_new_dispatch`
# below.

add_swmmvis_gui_test(test_nonspatial_adapters
    test_nonspatial_adapters.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/properties/swmmdataobjectpropertyadapter.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/properties/swmmpollutantpropertyadapter.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/properties/swmmlandusepropertyadapter.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/properties/swmmraingagepropertyadapter.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/properties/swmmtransectpropertyadapter.cpp
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    # The rain-gage adapter reconciles a gage's column when its path changes
    # (review R3), so it now needs the shared column reader — and that needs
    # the timeseries timestamp parser it is built on.
    ${CMAKE_SOURCE_DIR}/src/ui/util/externalcolumnfile.cpp
    ${CMAKE_SOURCE_DIR}/src/io/timeseriesparse.cpp
    # The rain-gage adapter reconciles its stored column against the file on
    # disk via ui/util/externalcolumnfile.
    ${CMAKE_SOURCE_DIR}/src/ui/util/externalcolumnfile.cpp
    ${CMAKE_SOURCE_DIR}/src/io/timeseriesparse.cpp
    # Headers listed explicitly so AUTOMOC picks up their Q_OBJECT macros.
    ${CMAKE_SOURCE_DIR}/include/ui/properties/swmmdataobjectpropertyadapter.h
    ${CMAKE_SOURCE_DIR}/include/ui/properties/swmmpollutantpropertyadapter.h
    ${CMAKE_SOURCE_DIR}/include/ui/properties/swmmlandusepropertyadapter.h
    ${CMAKE_SOURCE_DIR}/include/ui/properties/swmmraingagepropertyadapter.h
    ${CMAKE_SOURCE_DIR}/include/ui/properties/swmmtransectpropertyadapter.h
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
)

# swmmnodepropertyadapter.cpp references SWMMResultsLayer::nodeStat* +
# OutputStatsRegistry::identityFor + SWMMModelLayer::ensureUserFlagsModel;
# linking the real definitions pulls SWMMResultsLayer's full transitive chain.
# The unit test never sets a stats source or a layer, so those paths are
# unreachable — test_nodepropertyadapter_stubs.cpp supplies trivial link-only
# definitions instead, the same technique test_typeconversionflow uses for the
# SWMMModelLayer::apply*Convert methods. (Extracting a proper stats interface so
# the adapter no longer depends on that surface remains a Slice Z follow-up.)
add_swmmvis_gui_test(test_nodepropertyadapter
    test_nodepropertyadapter.cpp
    test_nodepropertyadapter_stubs.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/properties/swmmnodepropertyadapter.cpp
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/properties/swmmnodepropertyadapter.h
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    # The adapter's initialQualityRef() row references
    # initialQualitySummaryFor (engine-only helper, no further deps).
    ${CMAKE_SOURCE_DIR}/src/ui/properties/initialqualityeditref.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/properties/initialqualityeditref.h
    # G5 — groundwaterSourcesRef() row (pure engine query).
    ${CMAKE_SOURCE_DIR}/src/layers/gwsourcesummary.cpp
    ${CMAKE_SOURCE_DIR}/include/layers/gwsourcesummary.h
    # 1D↔2D coupling rows (engine read/write of [2D_NODE_COUPLING]).
    ${CMAKE_SOURCE_DIR}/src/layers/nodecoupling2d.cpp
    ${CMAKE_SOURCE_DIR}/include/layers/nodecoupling2d.h
)

# Virtual-junction delete / re-fuse prompt text for a fed node — a pure
# engine query (VJ_LATERAL_INFLOW_GUI_PLAN_2026-09-04), no layer dependencies.
add_swmmvis_gui_test(test_vjsourcesummary
    test_vjsourcesummary.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/vjsourcesummary.cpp
    ${CMAKE_SOURCE_DIR}/include/layers/vjsourcesummary.h
)

# TODO(Slice Z follow-up) — disabled. linkcompoundeditdialog.cpp now
# pulls TransectEditorDialog + TransectRegistry + LabeledPickerCombo +
# SWMMModelLayer::ensureTransectRegistry (all new after the Rule Model
# refactor) into the test link. Same fix as
# test_nodepropertyadapter above: split the dialog's transect-picker
# surface so the adapter test can compile without the full chain.
#
# add_swmmvis_gui_test(test_linkpropertyadapter test_linkpropertyadapter.cpp …)

# Conversion labels and real engine batch eligibility, atomicity and dependencies.
add_swmmvis_gui_test(test_typeconversionflow
    test_typeconversionflow.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/typeconversionflow.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/typeconversionflow.h
)

# Slice TA, §T.6 — covers the subcatchment-side `tag` Q_PROPERTY round-trip
#   (mirror of the Slice SA link test) + the metaobject writable contract
#   + `displayLabelFor` localization + rename-keeps-tag + multi-subcatch
#   isolation.
# Self-contained: pulls in the subcatch adapter and UnitSystem only.
add_swmmvis_gui_test(test_subcatchpropertyadapter
    test_subcatchpropertyadapter.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/properties/swmmsubcatchpropertyadapter.cpp
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/properties/swmmsubcatchpropertyadapter.h
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    # G3/G4 — groundwaterRef() summary text.
    ${CMAKE_SOURCE_DIR}/src/ui/properties/groundwatersummary.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/properties/groundwatersummary.h
    # outletRef() / setOutletRef(): the outlet, 2D mesh cells included.
    ${CMAKE_SOURCE_DIR}/src/layers/roofdelivery.cpp
    # The adapter's row builder references the USER_FLAGS surface
    # (userFlagsSummaryFor + SWMMModelLayer::ensureUserFlagsModel). Pull in the
    # two small real helpers; resolve the heavy layer method with a link stub
    # rather than the ~5000-line swmmmodellayer.cpp (the tag test has no layer).
    ${CMAKE_SOURCE_DIR}/src/ui/properties/userflagseditref.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/properties/userflagseditref.h
    ${CMAKE_SOURCE_DIR}/src/ui/models/userflagsmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/models/userflagsmodel.h
    swmmmodellayer_userflags_linkstub.cpp
    # The adapter's post-run stat* rows reference SWMMResultsLayer getters +
    # OutputStatsRegistry::identityFor — unreachable here (no stats source
    # is ever set), so link the trivial stubs instead of the results chain.
    test_propertyadapter_stats_stubs.cpp
)

# ── Slice SP — section / profile preview panels ─────────────────────────────
# SP.1: the engine cross-section sampler. Links only the sampler + the icon
# renderer's nominal-geom table; the assertions are engine-facing (does every
# surfaced shape build, does the sampled outline match swmm_xsect_full_properties)
# so this is the test that fails first if an engine update changes the xsect
# API or renumbers SWMM_XSectShape.
# Channel burn-in, phase P0 — gate V1 engine half: the reconstructed bed must
# agree with the engine's own xsect tables (CHANNEL_BURN_IN_PLAN_2026-09-21.md
# §8). Needs openswmm_engine, which tests/unit does not link.
add_swmmvis_gui_test(test_channelburn
    test_channelburn.cpp
    ${CMAKE_SOURCE_DIR}/src/mesh/channelburnprofile.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/xsectsampler.cpp
    ${CMAKE_SOURCE_DIR}/include/mesh/channelburnprofile.h
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/xsectsampler.h
)

# The culvert code catalog: HDS-5 chart, scale and inlet geometry per code, and the barrel
# shapes each code suits (workplans/CULVERT_CODE_EDITOR_2026-12-06.md).
add_swmmvis_gui_test(test_culvertcodes
    test_culvertcodes.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/properties/culvertcodes.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/properties/culvertcodes.h
)

# The culvert inlet drawings: views follow each code's HDS-5 description, every code paints a
# distinct tile in light and dark palettes (workplans/CULVERT_CODE_EDITOR_2026-12-06.md).
add_swmmvis_gui_test(test_culverticonrenderer
    test_culverticonrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/culverticonrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiondiagram.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/properties/culvertcodes.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/culverticonrenderer.h
)

# The culvert code chooser: family headings, the current code kept in view, unsuited codes
# dimmed, HDS-5 details, OK / Cancel / double-click / Enter, whole labels, size kept between
# openings (workplans/CULVERT_CODE_EDITOR_2026-12-06.md).
add_swmmvis_gui_test(test_culvertcodedialog
    test_culvertcodedialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/culvertcodedialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/culvertcodedialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/culverticonrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiondiagram.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/properties/culvertcodes.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/dialoglayoutpersistence.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/dialoglayoutwatcher.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/dialoglayoutwatcher.h
)

# Issue #15 Phase 5d-1b — the dimension handles of every parametric section, checked against
# the engine's own section.
add_swmmvis_gui_test(test_xsectdimensionhandles
    test_xsectdimensionhandles.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/xsectdimensionhandles.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/xsectsampler.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/xsectdimensionhandles.h
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/xsectsampler.h
    ${CMAKE_SOURCE_DIR}/include/ui/properties/xsectshapegeom.h
)

add_swmmvis_gui_test(test_xsectsampler
    test_xsectsampler.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/xsectsampler.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/xsecticonrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiondiagram.cpp
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectiongeometryprovider.cpp
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectiongeometryprovider.h
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/xsectsampler.h
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/xsecticonrenderer.h
    ${CMAKE_SOURCE_DIR}/include/ui/properties/xsectshapegeom.h
)

# The depth / open-top resolution the PROFILE PLOT uses. geom1 is a table index
# for STREET and IRREGULAR, so reading it as a depth drew a street conduit as a
# zero-height tube; nothing asserted the depth before, which is why that
# shipped. Engine-facing, so it fails first if geom1's meaning changes again.
add_swmmvis_gui_test(test_profile_street_xsect
    test_profile_street_xsect.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/xsectsampler.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/xsectsampler.h
)
target_compile_definitions(test_profile_street_xsect PRIVATE
    SWMMVIS_PSTREET_FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/data/inlets"
    SWMMVIS_PSTREET_OUTPUT_DIR="${CMAKE_SOURCE_DIR}/tests/output/profile_street")

# SP.2 / SP.6: diagram model, painter and the LID layer stacks. No engine
# calls — the model is a plain value, which is the point of the builder/painter
# split, so this one runs anywhere Qt does.
add_swmmvis_gui_test(test_sectiondiagram
    test_sectiondiagram.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiondiagram.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectionpreviewwidget.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/lidlayerdiagram.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectiondiagram.h
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectionpreviewwidget.h
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/lidlayerdiagram.h
)

# SP.3: the engine → model builders. Unlike test_sectiondiagram above this one
# DOES touch the engine (in-memory fixtures, no .inp), because the numbers on
# the leader labels — invert and crown elevations at each end — are the whole
# point of the builders and the only place a wrong one would surface.
add_swmmvis_gui_test(test_sectionmodelbuilders
    test_sectionmodelbuilders.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectionmodelbuilders.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/xsectsampler.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiondiagram.cpp
    ${CMAKE_SOURCE_DIR}/src/sectiongeometry/sectiongeometryprovider.cpp
    ${CMAKE_SOURCE_DIR}/include/sectiongeometry/sectiongeometryprovider.h
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectionmodelbuilders.h
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/xsectsampler.h
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectiondiagram.h
)

# AQUIFER_GROUNDWATER_EXCHANGE G2 — the two-zone aquifer illustration
# builder. Pure value → value: no engine, no widget, links the diagram model
# alone.
add_swmmvis_gui_test(test_aquiferdiagram
    test_aquiferdiagram.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/aquiferdiagram.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiondiagram.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/aquiferdiagram.h
    ${CMAKE_SOURCE_DIR}/include/ui/sectionview/sectiondiagram.h
)

# Inline cross-section geom1..geom4 — direct-edit fields surfaced next to
# the compound XSection dialog (both Property Browser + Attribute Table).
# Covers the shared shape/geom applicability helper and the link adapter's
# read-modify-write geom getters/setters. Lean link chain, same shape as
# test_subcatchpropertyadapter (the heavier test_linkpropertyadapter, which
# also drives LinkCompoundEditDialog, stays disabled pending a transect
# dependency split — see the commented block below).
add_swmmvis_gui_test(test_xsectgeominline
    test_xsectgeominline.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/properties/swmmlinkpropertyadapter.cpp
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/properties/swmmlinkpropertyadapter.h
    ${CMAKE_SOURCE_DIR}/include/ui/properties/xsectshapegeom.h
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    # The adapter's userFlagsRef() row references userFlagsSummaryFor +
    # SWMMModelLayer::ensureUserFlagsModel; pull in the two small helpers and
    # resolve the layer method with the existing link stub (no layer here).
    ${CMAKE_SOURCE_DIR}/src/ui/properties/userflagseditref.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/properties/userflagseditref.h
    ${CMAKE_SOURCE_DIR}/src/ui/models/userflagsmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/models/userflagsmodel.h
    swmmmodellayer_userflags_linkstub.cpp
    # Likewise initialQualityRef() → initialQualitySummaryFor.
    ${CMAKE_SOURCE_DIR}/src/ui/properties/initialqualityeditref.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/properties/initialqualityeditref.h
    # Post-run stat* rows → SWMMResultsLayer getters + identityFor stubs
    # (unreachable here — no stats source is ever set).
    test_propertyadapter_stats_stubs.cpp
)

# Slice BC, Phase 8.7.2 — pins the engine-ABI contract that
# `swmm_link_get_offset_up/dn` always returns offsets as **depth above the
# connecting node invert**, regardless of the source .inp's LINK_OFFSETS
# setting. The GUI's `profilenetworkadapter_model.cpp` removed the in-GUI
# elevation→depth re-conversion under this contract; this test guards the
# contract end-to-end via two fixtures describing the same physical
# conduit in DEPTH and ELEVATION mode.
#
# It also covers the pure half of the adapter (toNodeKind / renderRimDepth),
# which decides that a virtual junction draws as pipe rather than as a manhole
# and that its rendering-only [VIRTUAL_JUNCTIONS] MaxDepth — not the derived
# pipe crown — is where the ground line goes.
add_swmmvis_gui_test(test_profilenetworkadapter_model
    test_profilenetworkadapter_model.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/profilenetworkadapter.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profilenetworkadapter.h
    # buildPathStatic() calls ProfileBuilder::computeChainage; both files are
    # the pure-logic halves and link without the model layer.
    ${CMAKE_SOURCE_DIR}/src/plot/profilebuilder.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profilebuilder.h
)

add_swmmvis_gui_test(test_crschangedialog
    test_crschangedialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/crschangedialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/crschangedialog.h
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)

add_swmmvis_gui_test(test_aboutdialog
    test_aboutdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/aboutdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/aboutdialog.h
    ${CMAKE_SOURCE_DIR}/resources/about.qrc
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/dialoglayoutpersistence.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/dialoglayoutwatcher.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/dialoglayoutwatcher.h
)

# Slice IO-10 — relative-path picker widget unit test.
add_swmmvis_gui_test(test_fileopendialog
    test_fileopendialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/util/fileopendialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/relativepathpicker.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/relativepathpicker.h
)
set_property(TEST test_fileopendialog APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_FILE_OPEN_TEST_OUTPUT=${CMAKE_SOURCE_DIR}/workplans/artifacts/file_open_directories_2026-10-04/tests")

# Tutorial bug report (2026-10-17): the built-in .inp writer must be a Save As
# target, or the dialog never offers *.inp and the path normalizer turns the
# native dialog's "model.inp.oswp" into "model.inp.inp". Drives the LIVE
# FileFilterRegistry (engine plugin discovery), unlike the unit normalizer test.
add_swmmvis_gui_test(test_filefilterregistry
    test_filefilterregistry.cpp
    ${CMAKE_SOURCE_DIR}/src/plugins/filefilterregistry.cpp
    ${CMAKE_SOURCE_DIR}/include/plugins/filefilterregistry.h
    ${CMAKE_SOURCE_DIR}/src/project/saveaspathnormalizer.cpp
    ${CMAKE_SOURCE_DIR}/include/project/saveaspathnormalizer.h
)

add_swmmvis_gui_test(test_relativepathpicker
    test_relativepathpicker.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/relativepathpicker.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/relativepathpicker.h
)

# Slice IO-10 — IoPortabilityNormalizer pre-save check.
add_swmmvis_gui_test(test_ioportabilitynormalizer
    test_ioportabilitynormalizer.cpp
    ${CMAKE_SOURCE_DIR}/src/project/ioportabilitynormalizer.cpp
    ${CMAKE_SOURCE_DIR}/include/project/ioportabilitynormalizer.h
)

add_swmmvis_gui_test(test_selectionmanager
    test_selectionmanager.cpp
    ${CMAKE_SOURCE_DIR}/src/selection/selectionmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/selection/selectionmanager.h
)

add_swmmvis_gui_test(test_editgeometry
    test_editgeometry.cpp
    ${meshkit_SOURCE_DIR}/src/core/editgeometry.cpp
    ${meshkit_SOURCE_DIR}/include/core/editgeometry.h
)

# Volume-conserving weighted blend of rain-gage series. Reproduces the engine's
# boxcar reading of a rainfall table (Gage.cpp::updateAllGages).
add_swmmvis_gui_test(test_gageblend
    test_gageblend.cpp
    ${CMAKE_SOURCE_DIR}/src/core/gageblend.cpp
    ${CMAKE_SOURCE_DIR}/include/core/gageblend.h
)

# Thiessen area shares, interior sampling, IDW fallback, weight clustering.
add_swmmvis_gui_test(test_gageassignment
    test_gageassignment.cpp
    ${CMAKE_SOURCE_DIR}/src/core/gageassignment.cpp
    ${meshkit_SOURCE_DIR}/src/core/editgeometry.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcdt.cpp
    ${CMAKE_SOURCE_DIR}/include/core/gageassignment.h
    ${meshkit_SOURCE_DIR}/include/core/editgeometry.h
)
target_link_libraries(test_gageassignment PRIVATE predicates_lib)

# Smoke test for the reprojection primitive every layer uses when rendering
# in a canvas CRS different from the layer's own CRS. Links GDAL directly.
add_swmmvis_gui_test(test_layerreprojection
    test_layerreprojection.cpp
    ${CMAKE_SOURCE_DIR}/src/map/spatialreferencesystem.cpp
    ${CMAKE_SOURCE_DIR}/include/map/spatialreferencesystem.h
)
target_include_directories(test_layerreprojection PRIVATE ${GDAL_INCLUDE_DIRS})
target_link_libraries(test_layerreprojection PRIVATE GDAL::GDAL)

# Mesh generation (MESH_TRIANGLE_ENGINE_PLAN_2026-09-30.md): constrained
# Delaunay refinement with aligned quad strips, linking the public-domain
# predicates.
add_swmmvis_gui_test(test_meshgenerator
    test_meshgenerator.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshgenerator.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcdt.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/breaklinestrips.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/pslgprep.cpp
    ${meshkit_SOURCE_DIR}/src/core/editgeometry.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshpatch.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadregion.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadmatch.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadcleanup.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshgenerator.h
    ${meshkit_SOURCE_DIR}/include/mesh/meshresult.h
)
target_link_libraries(test_meshgenerator PRIVATE Qt6::Concurrent predicates_lib)

# End-to-end generator gates: conformity, holes, junctions, region tags,
# the angle bound, grading, coarseness, four-sided regions, determinism, timing.
add_swmmvis_gui_test(test_meshgenerator_v2
    ${meshkit_SOURCE_DIR}/tests/test_meshgenerator_v2.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshgenerator.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/quadblocks.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcdt.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/breaklinestrips.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/pslgprep.cpp
    ${meshkit_SOURCE_DIR}/src/core/editgeometry.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshpatch.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadregion.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadmatch.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadcleanup.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcellstats.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshgenerator.h
)
target_link_libraries(test_meshgenerator_v2 PRIVATE Qt6::Concurrent predicates_lib)

# Constrained Delaunay kernel: Delaunay property by brute force, constraint
# recovery, vertices on constraints, regions, cocircular input, and quality
# refinement (angle and size bounds, small input angles, fixed segments).
add_swmmvis_gui_test(test_meshcdt
    ${meshkit_SOURCE_DIR}/tests/test_meshcdt.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcdt.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshcdt.h
)
target_link_libraries(test_meshcdt PRIVATE predicates_lib)

add_swmmvis_gui_test(test_meshpatch
    test_meshpatch.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshgenerator.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcdt.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/breaklinestrips.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/pslgprep.cpp
    ${meshkit_SOURCE_DIR}/src/core/editgeometry.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshpatch.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadregion.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadmatch.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadcleanup.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshpatch.h
)
target_link_libraries(test_meshpatch PRIVATE Qt6::Concurrent predicates_lib)

# ── Quad modules kept by the overhaul (quality metrics, region geometry,
# pairing, cleanup). One executable per module so a regression names it.

# Header-only quad quality metrics (SJ, rectangularity, aspect,
# skew, convexity, default bounds, combined score).
add_swmmvis_gui_test(test_meshquadquality
    test_meshquadquality.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshquadquality.h
)

# Region geometry: normalization, turning angles, classification,
# validation against domains / holes, overlap, resampling.
add_swmmvis_gui_test(test_meshquadregion
    test_meshquadregion.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadregion.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshquadregion.h
)

# Template pairing, blossom gap pairing (vs brute force), unionQuad.
add_swmmvis_gui_test(test_meshquadmatch
    test_meshquadmatch.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadmatch.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadcleanup.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshquadmatch.h
)

# Doublet removal, diagonal swap, guarded smoothing, reorder.
add_swmmvis_gui_test(test_meshquadcleanup
    test_meshquadcleanup.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadcleanup.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshquadcleanup.h
)

add_swmmvis_gui_test(test_nninterpdegenerate
    test_nninterpdegenerate.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/naturalnbinterpolator.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcdt.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/naturalnbinterpolator.h
)
target_link_libraries(test_nninterpdegenerate PRIVATE predicates_lib)

# Characterization of the interpolator's NUMERIC output. test_nninterpdegenerate
# above asserts only on degenerate inputs, so it cannot catch a weight
# regression — which would silently change the mesh generator's no-DTM
# elevation fallback.
add_swmmvis_gui_test(test_nninterpvalues
    test_nninterpvalues.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/naturalnbinterpolator.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcdt.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/naturalnbinterpolator.h
)
target_link_libraries(test_nninterpvalues PRIVATE predicates_lib)

add_swmmvis_gui_test(test_dtmsampler
    test_dtmsampler.cpp
    ${CMAKE_SOURCE_DIR}/src/mesh/dtmsampler.cpp
    ${CMAKE_SOURCE_DIR}/include/mesh/dtmsampler.h
)
target_include_directories(test_dtmsampler PRIVATE ${GDAL_INCLUDE_DIRS})
target_link_libraries(test_dtmsampler PRIVATE GDAL::GDAL)

# PSLG preparation: hole-ring simplify/validate/densify/seed (serial and
# parallel), the y-banded point-in-rings index, and snapAndDedupe.
find_package(Qt6 REQUIRED COMPONENTS Concurrent)
add_swmmvis_gui_test(test_pslgprep
    test_pslgprep.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/pslgprep.cpp
    ${meshkit_SOURCE_DIR}/src/core/editgeometry.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/pslgprep.h
)
target_link_libraries(test_pslgprep PRIVATE Qt6::Concurrent)

# Boundary preparation (MESH_OVERHAUL_PLAN_2026-09-29.md Stage 1):
# straightness trimming, size resampling, coincidence flags.
add_swmmvis_gui_test(test_pslgtrim
    test_pslgtrim.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/pslgprep.cpp
    ${meshkit_SOURCE_DIR}/src/core/editgeometry.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/pslgprep.h
)
target_link_libraries(test_pslgtrim PRIVATE Qt6::Concurrent)

# Size field v2 (MESH_OVERHAUL_PLAN_2026-09-29.md Stage 2): terrain-error
# blocks, combined sources, clamps and gradation limiting. Built in the
# container harness during Phases 0-6; registered here in Phase 7.
add_swmmvis_gui_test(test_sizefield_v2
    test_sizefield_v2.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/sizefield.cpp
    ${CMAKE_SOURCE_DIR}/src/mesh/terrainsizefield.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/sizefield.h
    ${CMAKE_SOURCE_DIR}/include/mesh/terrainsizefield.h
)
target_include_directories(test_sizefield_v2 PRIVATE ${GDAL_INCLUDE_DIRS})
target_link_libraries(test_sizefield_v2 PRIVATE GDAL::GDAL)

add_swmmvis_gui_test(test_terrainerrorfield
    test_terrainerrorfield.cpp
    ${CMAKE_SOURCE_DIR}/src/mesh/terrainerrorfield.cpp
    ${CMAKE_SOURCE_DIR}/src/mesh/terrainlocalcopy.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcdt.cpp
)
target_include_directories(test_terrainerrorfield PRIVATE ${GDAL_INCLUDE_DIRS})
target_link_libraries(test_terrainerrorfield PRIVATE GDAL::GDAL Qt6::Concurrent predicates_lib)

# Graded size field: near-feature cap parity, Lipschitz growth bound, floor
# rule, determinism, budget coarsening.
add_swmmvis_gui_test(test_meshsizefield
    test_meshsizefield.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/sizefield.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/sizefield.h
)

# Terrain break-line extraction (MESH_OVERHAUL_PHASE6B_FEATURE_CAPTURE §2.1):
# steps, creases, building loops, a synthetic street, nodata, noise.
add_swmmvis_gui_test(test_terrainbreaklines
    test_terrainbreaklines.cpp
    ${CMAKE_SOURCE_DIR}/src/mesh/terrainbreaklines.cpp
    ${CMAKE_SOURCE_DIR}/include/mesh/terrainbreaklines.h
)

# Phase 6b + 8 end to end: street and city DEMs through extraction, the
# terrain size field and the generator (lines as mesh edges, streets as quad
# strips, the angle bound, grading). Writes review CSVs under
# tests/output/mesh_triangle_engine_2026-09-30.
add_swmmvis_gui_test(test_meshfeaturecapture
    test_meshfeaturecapture.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshgenerator.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcdt.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/breaklinestrips.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/pslgprep.cpp
    ${meshkit_SOURCE_DIR}/src/core/editgeometry.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshpatch.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadregion.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadmatch.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadcleanup.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcellstats.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/sizefield.cpp
    ${CMAKE_SOURCE_DIR}/src/mesh/terrainsizefield.cpp
    ${CMAKE_SOURCE_DIR}/src/mesh/terrainbreaklines.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshgenerator.h
)
target_link_libraries(test_meshfeaturecapture PRIVATE Qt6::Concurrent predicates_lib GDAL::GDAL)
target_compile_definitions(test_meshfeaturecapture PRIVATE
    SWMMVIS_MESH_FEATURE_OUTPUT_DIR="${CMAKE_SOURCE_DIR}/tests/output/mesh_triangle_engine_2026-09-30/feature_capture")
# The 1 km² city case takes a few seconds: lift the 30 s per-function guard.
set_tests_properties(test_meshfeaturecapture PROPERTIES
    TIMEOUT 600
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SWMMVIS_GUI_TEST_DATA=${GUI_TEST_DATA_DIR};QTEST_FUNCTION_TIMEOUT=300000")

# Aligned quad strips (MESH_TRIANGLE_ENGINE_PLAN_2026-09-30.md D12): facing
# break-line pairs, streets between curbs, conduit strips, crowded strips.
add_swmmvis_gui_test(test_meshstrips
    test_meshstrips.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshgenerator.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcdt.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/breaklinestrips.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/pslgprep.cpp
    ${meshkit_SOURCE_DIR}/src/core/editgeometry.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshpatch.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadregion.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcellstats.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/breaklinestrips.h
)
target_link_libraries(test_meshstrips PRIVATE Qt6::Concurrent predicates_lib)

# Hilbert renumbering: permutation validity, locality gain, idempotence.
add_swmmvis_gui_test(test_meshreorder
    test_meshreorder.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshreorder.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshreorder.h
)

# Mesh stage cache: payload round-trips, key sensitivity, pruning.
add_swmmvis_gui_test(test_meshstagecache
    test_meshstagecache.cpp
    ${CMAKE_SOURCE_DIR}/src/mesh/meshstagecache.cpp
    ${CMAKE_SOURCE_DIR}/src/map/mapextent.cpp
    ${CMAKE_SOURCE_DIR}/include/mesh/meshstagecache.h
)
target_include_directories(test_meshstagecache PRIVATE ${GDAL_INCLUDE_DIRS})
target_link_libraries(test_meshstagecache PRIVATE GDAL::GDAL)

# Batch sampler parity: sampleMany must be bit-identical to per-point
# DTMRaster::sampleMany must be bit-identical to per-point sampleAt().
add_swmmvis_gui_test(test_dtmraster_samplemany
    test_dtmraster_samplemany.cpp
    ${CMAKE_SOURCE_DIR}/src/mesh/dtmraster.cpp
    ${CMAKE_SOURCE_DIR}/include/mesh/dtmraster.h
)
target_include_directories(test_dtmraster_samplemany PRIVATE ${GDAL_INCLUDE_DIRS})
target_link_libraries(test_dtmraster_samplemany PRIVATE GDAL::GDAL)

# DEM-raster longitudinal profile sampler — the terrain peer of
# MeshProfileSampler. Pure logic over DTMSampler (bilinear) +
# SpatialReferenceSystem (canvas → raster CRS), so it links GDAL directly and
# pulls in no layer / widget graph.
add_swmmvis_gui_test(test_rasterprofilesampler
    test_rasterprofilesampler.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/rasterprofilesampler.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/rasterprofilesampler.h
    ${CMAKE_SOURCE_DIR}/include/plot/profilesection.h
    ${CMAKE_SOURCE_DIR}/src/mesh/dtmsampler.cpp
    ${CMAKE_SOURCE_DIR}/include/mesh/dtmsampler.h
    ${CMAKE_SOURCE_DIR}/src/map/spatialreferencesystem.cpp
    ${CMAKE_SOURCE_DIR}/include/map/spatialreferencesystem.h
)
target_include_directories(test_rasterprofilesampler PRIVATE ${GDAL_INCLUDE_DIRS})
target_link_libraries(test_rasterprofilesampler PRIVATE GDAL::GDAL)

# 2D two-zone groundwater preview dialog — guards that the placeholder stays
# a placeholder (no editable input) and that its vocabularies match the
# engine's draft [2D_AQUIFER] section.
add_swmmvis_gui_test(test_mesh2dgroundwaterdialog
    test_mesh2dgroundwaterdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/mesh2dgroundwaterdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/mesh2dgroundwaterdialog.h
    ${CMAKE_SOURCE_DIR}/include/ui/panels/groundwaterpanelwidgets.h
    ${CMAKE_SOURCE_DIR}/src/ui/panels/groundwaterpanelwidgets.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/overlaychrome.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/speciesattributes.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    # GG1: the dialog now drives the [2D_AQUIFER_NODE] bed table through this
    # model, and labels its fields in the project's units, so both link here.
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/mesh2daquifermodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/mesh2daquifermodel.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
)
# V4: the State tab's saved-run ledger table reads the 2D results file.
target_sources(test_mesh2dgroundwaterdialog PRIVATE
    ${CMAKE_SOURCE_DIR}/src/results/gwledgermodel.cpp
    ${CMAKE_SOURCE_DIR}/include/results/gwledgermodel.h
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dh5reader.cpp
    ${CMAKE_SOURCE_DIR}/include/io/mesh2dh5reader.h
)
target_include_directories(test_mesh2dgroundwaterdialog PRIVATE ${HDF5_INCLUDE_DIRS})
target_link_libraries(test_mesh2dgroundwaterdialog PRIVATE ${HDF5_C_LIBRARIES} Qt6::Svg)

# Per-cell 2D parameter registry — the single table the mesh toolbar, the
# Cell Data dialog and the cell property adapter all read. Layer-free by
# design (writes live in map/meshcommands.cpp), so this links nothing heavy.
add_swmmvis_gui_test(test_meshcellparams
    test_meshcellparams.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcellparams.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshcellparams.h
    ${meshkit_SOURCE_DIR}/include/mesh/meshresult.h    # GG0a — meshcellparams / inpmeshwriter / inpmeshreader reach the
    # mesh::infil* resolver, masks and tokens for the infil.* columns.
    ${meshkit_SOURCE_DIR}/include/mesh/meshinfil.h
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp

)

# LOAD_PERF Phase 2 — InpMeshReader tokenizer + coupling-map tag resolution.
# Same lean link set as test_inpmeshwriter (no app objects).
add_swmmvis_gui_test(test_inpmeshreader
    test_inpmeshreader.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/inpmeshreader.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshbctype.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/inpmeshreader.h
    ${meshkit_SOURCE_DIR}/include/mesh/meshbctype.h
    ${meshkit_SOURCE_DIR}/include/mesh/meshinfil.h
    ${meshkit_SOURCE_DIR}/include/mesh/meshresult.h
)

add_swmmvis_gui_test(test_inpmeshwriter
    test_inpmeshwriter.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/inpmeshwriter.cpp
    # patchAttributeSections coverage round-trips through the reader.
    ${meshkit_SOURCE_DIR}/src/mesh/inpmeshreader.cpp
    # inpmeshwriter.cpp now uses mesh::MeshBCTypes::inpToken for the BC
    # section serializer.
    ${meshkit_SOURCE_DIR}/src/mesh/meshbctype.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/inpmeshreader.h
    ${meshkit_SOURCE_DIR}/include/mesh/inpmeshwriter.h
    ${meshkit_SOURCE_DIR}/include/mesh/meshbctype.h
    ${meshkit_SOURCE_DIR}/include/mesh/meshresult.h    # GG0a — meshcellparams / inpmeshwriter / inpmeshreader reach the
    # mesh::infil* resolver, masks and tokens for the infil.* columns.
    ${meshkit_SOURCE_DIR}/include/mesh/meshinfil.h
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp

)

# TRI_QUAD_MESHING_PLAN phase G5 — SMS 2DM (ND / E3T / E4Q) import. Header-only
# mesh helpers (meshcellgeom.h) plus the reader; same lean link set.
add_swmmvis_gui_test(test_sms2dmreader
    test_sms2dmreader.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/sms2dmreader.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/sms2dmreader.h
    ${meshkit_SOURCE_DIR}/include/mesh/meshcellgeom.h
    ${meshkit_SOURCE_DIR}/include/mesh/meshinfil.h
    ${meshkit_SOURCE_DIR}/include/mesh/meshresult.h
)

# Slice BJ.2-lite — marching-triangles contour line extraction. Header-only
# templated algorithm; the test self-supplies triangle fixtures.
add_swmmvis_gui_test(test_marchingtriangles
    test_marchingtriangles.cpp
    ${CMAKE_SOURCE_DIR}/include/contour/marchingtriangles.h
)

# Slice BB-α — RasterColorRamp data type, HSV interpolation, built-in
# catalog, JSON round-trip. Self-contained: pulls in colorramp.cpp only.
add_swmmvis_gui_test(test_colorramp
    test_colorramp.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
)

# ColorRampEditorDialog stop table: Remove Stop removes the selected row's
# stop, also after a position edit reordered the ramp under the table.
add_swmmvis_gui_test(test_colorrampeditordialog
    test_colorrampeditordialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/colorrampeditordialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/colorrampeditordialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/colorbutton.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/colorbutton.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
)

# LOAD_PERF Phase 1 — OpenProgressModel weighting / monotonicity contract.
# Self-contained: pulls in loadprogress.cpp only.
add_swmmvis_gui_test(test_openprogress
    test_openprogress.cpp
    ${CMAKE_SOURCE_DIR}/src/core/loadprogress.cpp
    ${CMAKE_SOURCE_DIR}/include/core/loadprogress.h
)

# Slice BB-α — IntervalBinner (equal-interval / quantile / manual).
add_swmmvis_gui_test(test_intervalbinner
    test_intervalbinner.cpp
    ${CMAKE_SOURCE_DIR}/src/render/intervalbinner.cpp
    ${CMAKE_SOURCE_DIR}/include/render/intervalbinner.h
)

# Slice BI Phase 8.13.43-α — DataDefinedScalar (size/width by attribute).
add_swmmvis_gui_test(test_datadefinedscalar
    test_datadefinedscalar.cpp
    ${CMAKE_SOURCE_DIR}/src/render/datadefined.cpp
    ${CMAKE_SOURCE_DIR}/include/render/datadefined.h
)

# Slice BB-γ — CategoricalPalette named lookup + 7 Plotly categorical palettes.
add_swmmvis_gui_test(test_categoricalpalette
    test_categoricalpalette.cpp
    ${CMAKE_SOURCE_DIR}/src/render/categoricalpalette.cpp
    ${CMAKE_SOURCE_DIR}/include/render/categoricalpalette.h
)

# Slice BI-MK.1 Phase 8.13.40 — MultiKindRenderer (per-kind dispatch).
# Self-contained: pulls in the multikind impl + the same render/*.cpp
# subset that test_ifeaturerenderer compiles, since fromJson() factories
# the four concrete renderer classes.
add_swmmvis_gui_test(test_multikindrenderer
    test_multikindrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/multikindrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/legendsymbolitem.cpp
    # Slice BB-α — GraduatedRenderer depends on ColorRamp + IntervalBinner.
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/src/render/intervalbinner.cpp
    # Slice BI Phase 8.13.43-α — SingleSymbol gained DataDefinedScalar.
    ${CMAKE_SOURCE_DIR}/src/render/datadefined.cpp
    # Slice Z — RuleBasedRenderer depends on ExpressionEvaluator.
    ${CMAKE_SOURCE_DIR}/src/render/expressionevaluator.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/singlesymbolrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/graduatedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/categorizedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/renderers/rulebasedrenderer.cpp
    ${CMAKE_SOURCE_DIR}/include/render/multikindrenderer.h
    ${CMAKE_SOURCE_DIR}/include/render/featureref.h
    ${CMAKE_SOURCE_DIR}/include/render/symbollayer.h
    ${CMAKE_SOURCE_DIR}/include/render/symbolstyle.h
    ${CMAKE_SOURCE_DIR}/include/render/legendsymbolitem.h
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/include/render/intervalbinner.h
    ${CMAKE_SOURCE_DIR}/include/render/ifeaturerenderer.h
    ${CMAKE_SOURCE_DIR}/include/render/renderers/singlesymbolrenderer.h
    ${CMAKE_SOURCE_DIR}/include/render/renderers/graduatedrenderer.h
    ${CMAKE_SOURCE_DIR}/include/render/renderers/categorizedrenderer.h
    ${CMAKE_SOURCE_DIR}/include/render/renderers/rulebasedrenderer.h
)

# Slice CF.MVP — HDF5 reader for the engine's CF/UGRID 2D output file.
# Self-generates a tiny fixture .h5 in setUp so we don't depend on a
# running engine.
find_package(HDF5 REQUIRED COMPONENTS C)
add_swmmvis_gui_test(test_mesh2dh5reader
    test_mesh2dh5reader.cpp
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dh5reader.cpp
    ${CMAKE_SOURCE_DIR}/include/io/mesh2dh5reader.h
)
target_include_directories(test_mesh2dh5reader PRIVATE ${HDF5_INCLUDE_DIRS})
target_link_libraries(test_mesh2dh5reader PRIVATE ${HDF5_C_LIBRARIES})

# Particle tracer sidecar file, job and report (workplans/PARTICLE_TRACER_PLAN_2026-12-09.md
# phases 4 and 8; the tracer itself is the engine's particle tracking API since
# workplans/PARTICLE_TRACKING_ENGINE_API_2026-12-21.md). Writes a synthetic 2D results fixture
# (HDF5 directly) and the traces the engine computes to a reviewable folder under tests/gui/data.
add_swmmvis_gui_test(test_particletracefile
    test_particletracefile.cpp
    ${CMAKE_SOURCE_DIR}/src/output/particletracerun.cpp
    ${CMAKE_SOURCE_DIR}/src/output/particletracefile.cpp
    ${CMAKE_SOURCE_DIR}/src/output/particletracejob.cpp
    ${CMAKE_SOURCE_DIR}/src/output/particletracereport.cpp
    ${CMAKE_SOURCE_DIR}/include/output/particletracesolver.h
    ${CMAKE_SOURCE_DIR}/include/output/particletracerun.h
    ${CMAKE_SOURCE_DIR}/include/output/particletracefile.h
    ${CMAKE_SOURCE_DIR}/include/output/particletracejob.h
    ${CMAKE_SOURCE_DIR}/include/output/particletracereport.h
)
target_include_directories(test_particletracefile PRIVATE ${HDF5_INCLUDE_DIRS})
target_link_libraries(test_particletracefile PRIVATE ${HDF5_C_LIBRARIES} Qt6::Concurrent)
target_compile_definitions(test_particletracefile PRIVATE
    PARTICLE_TRACE_GUI_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/gui/data/output_particle_trace")

# V3/V4 (workplans/GW2D_AND_PIPE_REACTION_RESULTS_VISUALIZATION_PLAN_2026-10-14.md):
# a saved run's aquifer water/species ledgers and per-node aquifer exchange.
# The tests write small synthetic .h5 fixtures to a reviewable folder.
set(GW_RESULTS_TEST_OUTPUT_DIR "${CMAKE_SOURCE_DIR}/tests/output/gw_ledger_exchange_2026-10-30")
add_swmmvis_gui_test(test_gwledgermodel
    test_gwledgermodel.cpp
    gwresults_fixture.h
    ${CMAKE_SOURCE_DIR}/src/results/gwledgermodel.cpp
    ${CMAKE_SOURCE_DIR}/include/results/gwledgermodel.h
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dh5reader.cpp
    ${CMAKE_SOURCE_DIR}/include/io/mesh2dh5reader.h
)
add_swmmvis_gui_test(test_gwnetworkexchange
    test_gwnetworkexchange.cpp
    gwresults_fixture.h
    ${CMAKE_SOURCE_DIR}/src/plot/gwnetworkexchangesource.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/gwnetworkexchangesource.h
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dh5reader.cpp
    ${CMAKE_SOURCE_DIR}/include/io/mesh2dh5reader.h
)
foreach(_gw_results_test test_gwledgermodel test_gwnetworkexchange)
    target_include_directories(${_gw_results_test} PRIVATE ${HDF5_INCLUDE_DIRS})
    target_link_libraries(${_gw_results_test} PRIVATE ${HDF5_C_LIBRARIES})
    target_compile_definitions(${_gw_results_test} PRIVATE
        GW_RESULTS_TEST_OUTPUT="${GW_RESULTS_TEST_OUTPUT_DIR}")
endforeach()

# ArcGIS REST rendering — URL building, tile coordinate math, zoom selection,
# and axis-order correctness for XYZTileLayer (including the ESRI World Imagery
# builtin). Requires Qt6::Network (QNetworkAccessManager in XYZTileLayer ctor)
# and GDAL (OGRSpatialReference in XYZTileLayer ctor).
find_package(Qt6 REQUIRED COMPONENTS Network)
add_swmmvis_gui_test(test_arcgisrestrendering
    test_arcgisrestrendering.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/xyztilelayer.cpp
    ${CMAKE_SOURCE_DIR}/include/layers/xyztilelayer.h
    ${CMAKE_SOURCE_DIR}/src/layers/openswmmvislayer.cpp
    ${CMAKE_SOURCE_DIR}/include/layers/openswmmvislayer.h
    ${CMAKE_SOURCE_DIR}/src/map/mapextent.cpp
    ${CMAKE_SOURCE_DIR}/include/map/mapextent.h
    ${CMAKE_SOURCE_DIR}/src/map/spatialreferencesystem.cpp
    ${CMAKE_SOURCE_DIR}/include/map/spatialreferencesystem.h
    # Slice Z (RENDERING_RULE_MODEL_PLAN) — OpenSWMMVisLayer's new
    # Q_PROPERTY tabs (Temporal / Mask / Auxiliary Storage / Joins /
    # Diagrams) need their value-type operator== implementations linked
    # in for the MOC equality slot. XYZTileLayer::render also calls
    # BasemapRenderParams::applyTo.
    ${CMAKE_SOURCE_DIR}/src/render/temporalspec.cpp
    ${CMAKE_SOURCE_DIR}/src/render/maskspec.cpp
    ${CMAKE_SOURCE_DIR}/src/render/auxiliarystoragespec.cpp
    ${CMAKE_SOURCE_DIR}/src/render/joinspec.cpp
    ${CMAKE_SOURCE_DIR}/src/render/diagramspec.cpp
    ${CMAKE_SOURCE_DIR}/src/render/basemaprenderparams.cpp
)
target_link_libraries(test_arcgisrestrendering PRIVATE
    Qt6::Network
    GDAL::GDAL
)
target_include_directories(test_arcgisrestrendering PRIVATE ${GDAL_INCLUDE_DIRS})

# TilePyramidLayer — the shared tile cache + extent-based coarser-tile
# fallback behind GISRasterLayer/WMTSLayer. Self-contained: only the base
# class and the layer/value-type sources it drags in (same closure as
# test_arcgisrestrendering, minus the XYZ layer).
add_swmmvis_gui_test(test_tilepyramidfallback
    test_tilepyramidfallback.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/tilepyramidlayer.cpp
    ${CMAKE_SOURCE_DIR}/include/layers/tilepyramidlayer.h
    ${CMAKE_SOURCE_DIR}/src/layers/openswmmvislayer.cpp
    ${CMAKE_SOURCE_DIR}/include/layers/openswmmvislayer.h
    ${CMAKE_SOURCE_DIR}/src/map/mapextent.cpp
    ${CMAKE_SOURCE_DIR}/include/map/mapextent.h
    ${CMAKE_SOURCE_DIR}/src/map/spatialreferencesystem.cpp
    ${CMAKE_SOURCE_DIR}/include/map/spatialreferencesystem.h
    ${CMAKE_SOURCE_DIR}/src/render/temporalspec.cpp
    ${CMAKE_SOURCE_DIR}/src/render/maskspec.cpp
    ${CMAKE_SOURCE_DIR}/src/render/auxiliarystoragespec.cpp
    ${CMAKE_SOURCE_DIR}/src/render/joinspec.cpp
    ${CMAKE_SOURCE_DIR}/src/render/diagramspec.cpp
)
target_link_libraries(test_tilepyramidfallback PRIVATE
    GDAL::GDAL
)
target_include_directories(test_tilepyramidfallback PRIVATE ${GDAL_INCLUDE_DIRS})

# test_simulationoptionsdialog — re-enabled 2026-05-21 (Slice CW follow-up).
#
# The previous parking comment said this had to wait for the `swmmvis_core`
# static-lib extraction because including the dialog header (Q_OBJECT) made
# AUTOMOC generate moc_simulationoptionsdialog.cpp, which then needs every
# slot symbol — including Tab 5's CRS slots → OGR/GDAL cascade.
#
# Surgical unpark: do NOT pass the header in the source list (that's what
# forces AUTOMOC to process it).  The .cpp only calls *static* methods on
# SimulationOptionsDialog (parseEngineBool / formatEngineDateTime /
# oaDateFromQDateTime / etc.) — those symbols are defined in
# simulationoptionshelpers.cpp.  The test never instantiates the dialog,
# so the moc-generated vtable is never referenced, and the linker has no
# reason to pull in the spatial-tab slot bodies.
#
# If a future change adds a non-static helper to the test, the moc cascade
# re-emerges and the test must wait for swmmvis_core extraction or grow
# stubs for the slot bodies.
add_swmmvis_gui_test(test_simulationoptionsdialog
    test_simulationoptionsdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/simulationoptionshelpers.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)

# Scheduled hot-start saves table: the Format column ([FILES] SAVE HOTSTART
# ... LEGACY|NATIVE) and its combo delegate. The model header is listed so
# AUTOMOC sees its Q_OBJECT classes; the date delegate's OA-date helpers are
# static SimulationOptionsDialog members in simulationoptionshelpers.cpp (the
# same surgical arrangement as test_simulationoptionsdialog above).
add_swmmvis_gui_test(test_hotstartsavesmodel
    test_hotstartsavesmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/hotstartsavesmodel.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/hotstartsavesmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/simulationoptionshelpers.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)

# Climatology dialog — instantiated against a synthetic BUILDING engine; the
# dialog is dependency-light (Qt Widgets + the swmm_climate_* engine ABI only).
add_swmmvis_gui_test(test_meshsnowmodel
    test_meshsnowmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/models/meshsnowmodel.cpp
)

add_swmmvis_gui_test(test_climatologydialog
    test_climatologydialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/climatologydialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/climatologydialog.cpp
    # The climate-file row is a RelativePathPicker, so the project's relative
    # path convention applies to it like every other secondary file reference.
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/relativepathpicker.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/relativepathpicker.cpp
)

# Excel-style copy / paste for editor tables. The helper itself comes from the
# swmmvis_tableclipboard library every GUI test links.
add_swmmvis_gui_test(test_tableclipboard
    test_tableclipboard.cpp
)

# Phase B.1 of docs/RENDERING_5M_PLAN.md — interactive spike that
# verifies `QPainter::beginNativePainting()` works on the host's Qt /
# GL build before we commit the canvas viewport swap. Not registered
# with CTest; build with `cmake --build . --target spike_glnativepaint`
# and run interactively.
find_package(Qt6 COMPONENTS OpenGL OpenGLWidgets QUIET)
if(TARGET Qt6::OpenGL AND TARGET Qt6::OpenGLWidgets)
    add_executable(spike_glnativepaint spike_glnativepaint.cpp)
    set_target_properties(spike_glnativepaint PROPERTIES
        AUTOMOC ON)
    target_link_libraries(spike_glnativepaint PRIVATE
        Qt6::Core Qt6::Gui Qt6::Widgets Qt6::OpenGL Qt6::OpenGLWidgets)
endif()

# Phase B.RHI.1 of docs/RENDERING_5M_PLAN.md — interactive spike that
# verifies Qt's scene graph + QRhi (Metal on macOS, Vulkan/D3D11
# elsewhere) renders QSGGeometryNode geometry correctly in the host's
# Qt build. Pivot away from the OpenGL renderer that hit unfixable
# QPainter fill bugs on Apple Silicon — see the plan doc.
find_package(Qt6 COMPONENTS Quick QUIET)
if(TARGET Qt6::Quick)
    add_executable(spike_qsgnode spike_qsgnode.cpp)
    set_target_properties(spike_qsgnode PROPERTIES
        AUTOMOC ON)
    target_link_libraries(spike_qsgnode PRIVATE
        Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Quick)
endif()

# 3D globe viewer P0 (plan workplans/3D_GLOBE_VIEWER_PLAN_2026-12-05.md section 7): depth
# order offscreen and in a QQuickRhiItem hosted by a QQuickWidget, 6M cells and 1M streaks
# per backend. A measurement: it skips unless SWMMVIS_SPIKE_GLOBE=1, so the suite only checks
# that it builds. Links Qt only; reports go to tests/output/globe3d/p0/.
find_package(Qt6 COMPONENTS GuiPrivate Quick QuickWidgets ShaderTools QUIET)
if(TARGET Qt6::GuiPrivate AND TARGET Qt6::Quick AND TARGET Qt6::QuickWidgets AND TARGET Qt6::ShaderTools)
    add_executable(test_spike_globe3d test_spike_globe3d.cpp globe3d/globe3dspike.h)
    set_target_properties(test_spike_globe3d PROPERTIES AUTOMOC ON)
    target_include_directories(test_spike_globe3d PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(test_spike_globe3d PRIVATE
        SWMMVIS_GLOBE3D_OUTPUT_DIR="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p0")
    target_link_libraries(test_spike_globe3d PRIVATE
        Qt6::Core Qt6::Gui Qt6::GuiPrivate Qt6::Widgets Qt6::Quick Qt6::QuickWidgets Qt6::Test)
    # The depth scene also in GLSL 120, for the OpenGL 2.1 context the application gets today.
    qt_add_shaders(test_spike_globe3d "globe3d_spike_depth_shaders"
        GLSL "120,330,300es"
        PREFIX "/spike3d"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/globe3d/shaders"
        FILES
            globe3d/shaders/spike_depth.vert
            globe3d/shaders/spike_depth.frag
            globe3d/shaders/spike_logdepth.frag)
    # texelFetch, integer attributes and gl_VertexIndex need GLSL 330.
    qt_add_shaders(test_spike_globe3d "globe3d_spike_shaders"
        GLSL "330,300es"
        PREFIX "/spike3d"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/globe3d/shaders"
        FILES
            globe3d/shaders/spike_cells.vert
            globe3d/shaders/spike_cells.frag
            globe3d/shaders/spike_streak.vert
            globe3d/shaders/spike_streak.frag)
    # Compute has no GLSL 330 form; 430 is what an OpenGL device with compute would take.
    qt_add_shaders(test_spike_globe3d "globe3d_spike_compute"
        GLSL "430"
        PREFIX "/spike3d"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/globe3d/shaders"
        FILES
            globe3d/shaders/spike_advect.comp)
    add_test(NAME test_spike_globe3d COMMAND test_spike_globe3d)
    set_tests_properties(test_spike_globe3d PROPERTIES
        LABELS "gui"
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# Simulation Status "2D Err (%)" column — runs the real SimulationRunner
# (in-process engine) wired to a real SimulationStatusModel against a minimal
# inline 2D model and a minimal 1D model. Run artifacts land in
# tests/gui/data/output_simstatus2derr/ for post-test review.
find_package(Qt6 REQUIRED COMPONENTS Concurrent)
# Headers are listed explicitly because they live in include/ (not next to
# the .cpp), so AUTOMOC would otherwise skip their Q_OBJECT moc output.
add_swmmvis_gui_test(test_simstatus_2derr
    test_simstatus_2derr.cpp
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dlivevariables.cpp
    ${CMAKE_SOURCE_DIR}/src/simulation/simulationrunner.cpp
    ${CMAKE_SOURCE_DIR}/src/io/lidstates.cpp
    ${CMAKE_SOURCE_DIR}/src/simulation/simulationstatusmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/simulation/simulationrunner.h
    ${CMAKE_SOURCE_DIR}/include/simulation/simulationstatusmodel.h
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
)
target_link_libraries(test_simstatus_2derr PRIVATE Qt6::Concurrent)

# Last-point-of-capture contract for runs: open failure, a throwing worker
# (SWMMVIS_TEST_FAULT=step:bad_alloc) and a numerical abort each end in
# finished(false, code, message) + an "ERROR [code]" child row + a
# <stem>.runlog.txt — never in std::terminate. Same lean link set.
add_swmmvis_gui_test(test_simrunner_failures
    test_simrunner_failures.cpp
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dlivevariables.cpp
    ${CMAKE_SOURCE_DIR}/src/simulation/simulationrunner.cpp
    ${CMAKE_SOURCE_DIR}/src/io/lidstates.cpp
    ${CMAKE_SOURCE_DIR}/src/simulation/simulationstatusmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/simulation/simulationrunner.h
    ${CMAKE_SOURCE_DIR}/include/simulation/simulationstatusmodel.h
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
)
target_link_libraries(test_simrunner_failures PRIVATE Qt6::Concurrent)

add_swmmvis_gui_test(test_component_execution
    test_component_execution.cpp
    ${CMAKE_SOURCE_DIR}/src/simulation/componentexecution.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/componentexecutiondialog.cpp
    ${CMAKE_SOURCE_DIR}/include/simulation/componentexecution.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/componentexecutiondialog.h
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dlivevariables.cpp
    ${CMAKE_SOURCE_DIR}/src/simulation/simulationrunner.cpp
    ${CMAKE_SOURCE_DIR}/src/io/lidstates.cpp
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/simulation/simulationrunner.h
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h)
target_link_libraries(test_component_execution PRIVATE Qt6::Concurrent)

# Open in Composer: the composition written from the saved model, the command that opens
# Composer on it, and its dialog. A stand-in program records its arguments; no real Composer.
add_swmmvis_gui_test(test_composerlaunch
    test_composerlaunch.cpp
    ${CMAKE_SOURCE_DIR}/src/simulation/componentexecution.cpp
    ${CMAKE_SOURCE_DIR}/include/simulation/componentexecution.h
    ${CMAKE_SOURCE_DIR}/src/simulation/composerlaunch.cpp
    ${CMAKE_SOURCE_DIR}/include/simulation/composerlaunch.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/composeropendialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/composeropendialog.h
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dlivevariables.cpp
    ${CMAKE_SOURCE_DIR}/src/simulation/simulationrunner.cpp
    ${CMAKE_SOURCE_DIR}/src/io/lidstates.cpp
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/simulation/simulationrunner.h
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h)
target_link_libraries(test_composerlaunch PRIVATE Qt6::Concurrent)
target_compile_definitions(test_composerlaunch PRIVATE
    COMPOSER_OUTPUT_DIRECTORY="${CMAKE_SOURCE_DIR}/tests/output/registry/composer")

# Worker-owned native checkpoint sessions; value results and path protection.
add_swmmvis_gui_test(test_checkpointworker
    test_checkpointworker.cpp
    ${CMAKE_SOURCE_DIR}/src/simulation/checkpointworker.cpp
    ${CMAKE_SOURCE_DIR}/include/simulation/checkpointworker.h
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dlivevariables.cpp
    ${CMAKE_SOURCE_DIR}/src/simulation/simulationrunner.cpp
    ${CMAKE_SOURCE_DIR}/src/io/lidstates.cpp
    ${CMAKE_SOURCE_DIR}/include/simulation/simulationrunner.h
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
)
target_link_libraries(test_checkpointworker PRIVATE Qt6::Concurrent)

# SimulationRunner on EPA SWMM 5.2.4 through the bundled versioned worker
# (cmake/EngineVersions.cmake): protocol, engine identity in the .out, the
# skip+warn backports, and a loud failure when no worker exists for a version.
if(TARGET openswmm_legacy_worker_524)
    add_swmmvis_gui_test(test_simrunner_legacy_524
        test_simrunner_legacy_524.cpp
        ${CMAKE_SOURCE_DIR}/src/io/mesh2dlivevariables.cpp
        ${CMAKE_SOURCE_DIR}/src/simulation/simulationrunner.cpp
    ${CMAKE_SOURCE_DIR}/src/io/lidstates.cpp
        ${CMAKE_SOURCE_DIR}/src/simulation/simulationstatusmodel.cpp
        ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
        ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
        ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
        ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
        ${CMAKE_SOURCE_DIR}/include/simulation/simulationrunner.h
        ${CMAKE_SOURCE_DIR}/include/simulation/simulationstatusmodel.h
        ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    )
    target_link_libraries(test_simrunner_legacy_524 PRIVATE Qt6::Concurrent)
    add_dependencies(test_simrunner_legacy_524 openswmm_legacy_worker_524)
endif()

# LayerTreeModel test (test_layertreemodel.cpp) is parked until the
# `swmmvis_core` static-library extraction lands. Compiling layertreepanel.cpp
# in isolation pulls in Qt6Network + GIS layer + WMS dialog code — too much to
# manually mirror in a leaf test. Tracked under "Known follow-ups" in
# docs/GUI_IMPLEMENTATION_PLAN.md.

# ─────────────────────────────────────────────────────────────────────────
# test_typedselection / test_asyncload — coverage for two Windows-adaptation
# commits: a35798e (fix(selection): typed per-kind selection/visibility) and
# 82fc82b (feat(load): async model load).
#
# Both drive the real SWMMModelLayer (Q_OBJECT, ~6750-line .cpp), which has
# never been linked into a tests/gui/ binary before: AUTOMOC-generating its
# header pulls the whole swmmmodellayer.cpp translation unit in (every
# symbol it transitively touches — the render/rule/sublayer stack, ~10
# data-object registries, GDAL/OGR — must resolve at link time), and there
# is no narrow seam to cherry-pick around that (see the three still-disabled
# tests further up this file for prior attempts at exactly that).
#
# Root CMakeLists.txt assembles PROJECT_SOURCES — essentially every .cpp/.h
# the shipping SWMMVis app compiles — BEFORE add_subdirectory(tests) runs,
# so it is visible here via ordinary CMake variable scoping. Building our
# own executable from that same list (minus src/main.cpp) compiles exactly
# what the app already compiles successfully, sidestepping the missing-
# symbol whack-a-mole entirely.
# PROJECT_SOURCES entries are written relative to the ROOT source dir (the
# scope it was assembled in) — e.g. "include/swmmvis.h". Reused as-is here,
# CMake would resolve them relative to THIS directory (tests/gui/) instead
# and fail to find them, so every relative entry is re-rooted at
# CMAKE_SOURCE_DIR; entries that are already absolute (icon/resource paths
# set via CMAKE_CURRENT_SOURCE_DIR at root scope) pass through unchanged.
set(SWMMVIS_TEST_SOURCES "")
foreach(_swmmvis_src ${PROJECT_SOURCES})
    if(IS_ABSOLUTE "${_swmmvis_src}")
        list(APPEND SWMMVIS_TEST_SOURCES "${_swmmvis_src}")
    else()
        list(APPEND SWMMVIS_TEST_SOURCES "${CMAKE_SOURCE_DIR}/${_swmmvis_src}")
    endif()
endforeach()
list(REMOVE_ITEM SWMMVIS_TEST_SOURCES "${CMAKE_SOURCE_DIR}/src/main.cpp")
# forms/swmmvis.ui is listed as a direct SOURCE (not merely found via
# CMAKE_AUTOUIC_SEARCH_PATHS) in PROJECT_SOURCES. AUTOUIC's generated-header
# rule for a directly-listed .ui source is keyed by its path relative to
# CMAKE_CURRENT_BINARY_DIR, not per-target — fine for the single SWMMVis
# target, but our TWO new targets share this directory's binary dir, so
# both would emit a "generate tests/gui/forms/ui_swmmvis.h" ninja rule and
# collide. Drop it from the source list; CMAKE_AUTOUIC_SEARCH_PATHS=forms
# (set at root scope, inherited here) still lets AUTOUIC find and generate
# it on demand — into each target's own <target>_autogen dir — for
# whichever .cpp does `#include "ui_swmmvis.h"`.
list(REMOVE_ITEM SWMMVIS_TEST_SOURCES "${CMAKE_SOURCE_DIR}/forms/swmmvis.ui")

# On Apple, SWMMVis adds this Objective-C++ source via target_sources()
# rather than through PROJECT_SOURCES, and links AppKit. It's needed here
# too: src/swmmvisapplication.cpp (part of PROJECT_SOURCES) calls
# openswmmvis::platform::attachAsChildWindow() under an Apple-only #ifdef,
# and that symbol is defined in this .mm file.
set(SWMMVIS_TEST_EXTRA_SOURCES "")
if(APPLE)
    list(APPEND SWMMVIS_TEST_EXTRA_SOURCES ${CMAKE_SOURCE_DIR}/src/platform/macoswindowutils.mm)
endif()

# Mirrors target_link_libraries(SWMMVis ...) at the top of the root
# CMakeLists.txt — every one of these libraries is transitively required by
# some file in PROJECT_SOURCES.
find_package(Qt6 REQUIRED COMPONENTS OpenGL OpenGLWidgets Network Concurrent
    Svg Charts Qml Quick QuickWidgets PrintSupport)
find_package(HDF5 REQUIRED COMPONENTS C)

function(swmmvis_link_full_app_deps TEST_NAME)
    target_link_libraries(${TEST_NAME} PRIVATE meshkit::core_qt meshkit::io_qt)
    # CMAKE_AUTOUIC_SEARCH_PATHS is set to the RELATIVE path "forms" at root
    # scope, resolved against each target's own CMAKE_CURRENT_SOURCE_DIR —
    # "forms" under the root source dir for SWMMVis, but under tests/gui/
    # (nonexistent) for targets defined here. src/swmmvis.cpp's
    # `#include "ui_swmmvis.h"` needs forms/swmmvis.ui found via an absolute
    # search path instead.
    set_target_properties(${TEST_NAME} PROPERTIES
        AUTOUIC_SEARCH_PATHS "${CMAKE_SOURCE_DIR}/forms")
    target_include_directories(${TEST_NAME} PRIVATE
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_SOURCE_DIR}/forms
        ${GDAL_INCLUDE_DIRS}
        ${HDF5_INCLUDE_DIRS}
    )
    target_link_libraries(${TEST_NAME} PRIVATE
        Qt6::Widgets Qt6::OpenGL Qt6::OpenGLWidgets Qt6::Network Qt6::Concurrent
        Qt6::Svg Qt6::Charts Qt6::Qml Qt6::Quick Qt6::QuickWidgets Qt6::PrintSupport
        Qt6::GuiPrivate
        GDAL::GDAL HydroCoupleOgc::HydroCoupleOgc
        OpenSSL::SSL OpenSSL::Crypto nanoflann::nanoflann
        $<$<TARGET_EXISTS:QPropertyModel>:QPropertyModel>
        openswmm_engine predicates_lib ${HDF5_C_LIBRARIES}
    )
    if(APPLE)
        target_link_libraries(${TEST_NAME} PRIVATE "-framework AppKit")
    endif()
endfunction()

# The app's sources, compiled once for every whole-app test. Resource files stay
# with each test, so a test has exactly the resources it lists.
set(SWMMVIS_APP_TESTLIB_SOURCES ${SWMMVIS_TEST_SOURCES} ${SWMMVIS_TEST_EXTRA_SOURCES})
list(FILTER SWMMVIS_APP_TESTLIB_SOURCES EXCLUDE REGEX "\\.qrc$")
set(_swmmvis_app_testlib_compiled ${SWMMVIS_APP_TESTLIB_SOURCES})
list(FILTER _swmmvis_app_testlib_compiled EXCLUDE REGEX "^${meshkit_SOURCE_DIR}/(src|include)/")
add_library(swmmvis_app_testlib OBJECT ${_swmmvis_app_testlib_compiled})
set_target_properties(swmmvis_app_testlib PROPERTIES AUTOMOC ON)
target_link_libraries(swmmvis_app_testlib PRIVATE
    meshkit::runtime openswmmvis_extensions openswmmvis_ai swmmvis_tableclipboard
    Qt6::Core Qt6::Gui Qt6::Widgets)
_swmmvis_gui_test_app_extras(swmmvis_app_testlib ${SWMMVIS_APP_TESTLIB_SOURCES})
swmmvis_link_full_app_deps(swmmvis_app_testlib)

add_swmmvis_gui_test(test_user_feedback
    test_user_feedback.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
swmmvis_link_full_app_deps(test_user_feedback)
set_property(TEST test_user_feedback APPEND PROPERTY ENVIRONMENT "QT_QUICK_BACKEND=software")

# Phase 7 — the WFS service dialog and its layer. The first tests this
# program has for any of its OGC services: WMS, WMTS and WCS have none.
# Needs the full app sources because WFSLayer derives from GISVectorLayer,
# which reaches the whole render/rule/attribute stack.
add_swmmvis_gui_test(test_wfsservice
    test_wfsservice.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_wfsservice)

# a35798e — typed per-kind selection/visibility on SWMMModelLayer.
add_swmmvis_gui_test(test_typedselection
    test_typedselection.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_typedselection)

# W0: actual rectangular/polygonal cell-tool gestures on a mesh-only canvas.
add_swmmvis_gui_test(test_meshselectionjourney
    test_meshselectionjourney.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
swmmvis_link_full_app_deps(test_meshselectionjourney)

# Owner 2026-12-10 (P2..P5): mesh picking on a mesh-only canvas: the edge tool through a
# progressive load, grid-backed vertex and edge picks, the clicked side of an interior edge.
add_swmmvis_gui_test(test_meshpick
    test_meshpick.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
swmmvis_link_full_app_deps(test_meshpick)

# Object Browser refresh on data-object mutations — dataObjectsChanged →
# coalesced tree reload, registry-preferred counts (staged adds visible
# before saveToEngine; deletes disappear despite the engine-side row).
add_swmmvis_gui_test(test_objectbrowser_tree_refresh
    test_objectbrowser_tree_refresh.cpp
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc # real icons: themed-glyph check
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_objectbrowser_tree_refresh)

# 82fc82b — async model load (SWMMModelLayer::openEngineForPath/
# adoptOpenEngine, SWMMVisProjectWindow::loadModelAsync). Also constructs a
# real SWMMVisProjectWindow (a QWidget), so the .cpp uses QTEST_MAIN (full
# QApplication) rather than QTEST_APPLESS_MAIN, even though it still runs
# under the offscreen QPA like every other gui test.
add_swmmvis_gui_test(test_asyncload
    test_asyncload.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    # The app's resource bundle carries qrc:/openswmm/qml/swmmlayer.qml, which
    # MapCanvas loads into its QQuickWidget. It is attached to the SWMMVis
    # executable only, so every other gui test runs with NO QSG renderers and
    # can never exercise the GPU overlay. blankProjectAddedObjectsRender's
    # qsg-overlay row needs the real thing.
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
swmmvis_link_full_app_deps(test_asyncload)

# EV2 native load/save boundaries and stable extension session identities.
add_swmmvis_gui_test(test_extensionlifecycle
    test_extensionlifecycle.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
target_compile_definitions(test_extensionlifecycle PRIVATE
    SDK_NATIVE_STATE_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/extension_events_2026-10/ev2/native"
    SDK_NATIVE_STATE_FIXTURE_PATH="${PROJECT_SOURCE_DIR}/tests/extensions/data/model.inp")
swmmvis_link_full_app_deps(test_extensionlifecycle)

# EV3 canonical layer/model/results observations and native view-controller commands.
add_swmmvis_gui_test(test_extensionviewevents
    test_extensionviewevents.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
target_compile_definitions(test_extensionviewevents PRIVATE
    SDK_NATIVE_VIEW_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/extension_events_2026-10/ev3/native"
    SDK_NATIVE_VIEW_FIXTURE_PATH="${PROJECT_SOURCE_DIR}/tests/extensions/data/model.inp")
swmmvis_link_full_app_deps(test_extensionviewevents)

add_swmmvis_gui_test(test_timeserieslayer
    test_timeserieslayer.cpp
    test_timeseriesassignment_transaction.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc)
swmmvis_link_full_app_deps(test_timeserieslayer)

# Zoom to Layer on the 2D mesh, the 1D output and the 2D output.
add_swmmvis_gui_test(test_zoomtolayer
    test_zoomtolayer.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc)
swmmvis_link_full_app_deps(test_zoomtolayer)

# EV4 accepted attempts, reused rows, cancellation and terminal history in the native controller.
add_swmmvis_gui_test(test_extensionactivity
    test_extensionactivity.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
target_compile_definitions(test_extensionactivity PRIVATE
    SDK_NATIVE_ACTIVITY_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/extension_events_2026-10/ev4/native"
    SDK_NATIVE_ACTIVITY_FIXTURE_PATH="${PROJECT_SOURCE_DIR}/tests/extensions/data/model.inp")
swmmvis_link_full_app_deps(test_extensionactivity)

# R2 runs with options (IModelRuns): live and other inputs, output folders, refusals, files.
add_swmmvis_gui_test(test_extensionmodelruns
    test_extensionmodelruns.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
target_compile_definitions(test_extensionmodelruns PRIVATE
    SDK_MODEL_RUNS_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/extension_engine_run_results_2026-12/r2/native"
    SDK_MODEL_RUNS_FIXTURE_PATH="${PROJECT_SOURCE_DIR}/tests/extensions/data/model.inp"
    SDK_MODEL_RUNS_2D_FIXTURE_PATH="${PROJECT_SOURCE_DIR}/examples/swashes_ritter_dry_dam_break/2d_explicit.inp")
swmmvis_link_full_app_deps(test_extensionmodelruns)

# The 2D mesh layer's visibility and styling across a project save and reopen, through the
# main window's asynchronous mesh load.
add_swmmvis_gui_test(test_meshlayerpersistence
    test_meshlayerpersistence.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
target_compile_definitions(test_meshlayerpersistence PRIVATE
    MESH_LAYER_PERSISTENCE_OUTPUT="${PROJECT_SOURCE_DIR}/tests/output/mesh_layer_persistence"
    MESH_LAYER_PERSISTENCE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/data/mini_2d.inp")
swmmvis_link_full_app_deps(test_meshlayerpersistence)

# R4 run participants (IRunParticipants): forcing through a participant, a throwing participant,
# a refused prepare, the idle overhead, refusals, a context destroyed mid-run, the interval.
add_swmmvis_gui_test(test_extensionrunparticipants
    test_extensionrunparticipants.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
target_compile_definitions(test_extensionrunparticipants PRIVATE
    SDK_RUN_PARTICIPANTS_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/extension_engine_run_results_2026-12/r4/native"
    SDK_RUN_PARTICIPANTS_FIXTURE_PATH="${PROJECT_SOURCE_DIR}/tests/extensions/data/model.inp")
swmmvis_link_full_app_deps(test_extensionrunparticipants)

# IModelFiles: opening a model file as File > Open does, an already-open one focused, refusals.
add_swmmvis_gui_test(test_extensionmodelfiles
    test_extensionmodelfiles.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
target_compile_definitions(test_extensionmodelfiles PRIVATE
    SDK_MODEL_FILES_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/extension_model_files_2026-12/native"
    SDK_MODEL_FILES_FIXTURE_PATH="${PROJECT_SOURCE_DIR}/tests/extensions/data/model.inp")
swmmvis_link_full_app_deps(test_extensionmodelfiles)

# R3 results cursors (IResultsReader) and attached files (IResultsAttachment): 1D series against
# the time-series panel, 2D frames against the map, a worker cursor during playback.
add_swmmvis_gui_test(test_extensionresultsreader
    test_extensionresultsreader.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
target_compile_definitions(test_extensionresultsreader PRIVATE
    SDK_RESULTS_READER_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/extension_engine_run_results_2026-12/r3/native"
    SDK_RESULTS_1D_FIXTURE_PATH="${PROJECT_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
    SDK_RESULTS_2D_FIXTURE_PATH="${PROJECT_SOURCE_DIR}/examples/swashes_ritter_dry_dam_break/2d_explicit.inp")
swmmvis_link_full_app_deps(test_extensionresultsreader)

# Double-click must FINISH a drawing including the point clicked. Qt sends only
# one press per double-click pair, so the tools' removeLast() was deleting the
# user's closing vertex — and for a 3-gesture polygon that dropped the shape
# below commit()'s vertex floor, creating nothing at all, silently. Drives the
# real subcatchment tool on a real MapCanvas, like test_asyncload above.
add_swmmvis_gui_test(test_drawtool_doubleclick
    test_drawtool_doubleclick.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_drawtool_doubleclick)

# 3D globe viewer P1: every map tool runs on an IMapSurface (a fake view with a fixed affine
# transform drives each tool's coordinate helpers), and MapCanvas relays its signals through
# IMapSurface::notifier().
add_swmmvis_gui_test(test_mapsurface_tools
    test_mapsurface_tools.cpp
    fakemapsurface.h
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_mapsurface_tools)

# 3D globe viewer P2.1 and P2.2 (workplans/3D_GLOBE_VIEWER_P2_SUBPLAN_2026-12-06.md section 4): the
# scene's world frame against PROJ, the one camera model, the tile pyramid and the navigation
# gestures. No Qt Quick; reports go to tests/output/globe3d/p2/scene/.
set(SWMMVIS_SCENE_MATH_SOURCES
    ${CMAKE_SOURCE_DIR}/include/scene/scenemath.h
    ${CMAKE_SOURCE_DIR}/include/scene/geoframe.h
    ${CMAKE_SOURCE_DIR}/src/scene/geoframe.cpp
    ${CMAKE_SOURCE_DIR}/include/scene/scenecameramodel.h
    ${CMAKE_SOURCE_DIR}/src/scene/scenecameramodel.cpp
    ${CMAKE_SOURCE_DIR}/include/scene/heightfield.h
    ${CMAKE_SOURCE_DIR}/src/scene/heightfield.cpp
    ${CMAKE_SOURCE_DIR}/include/scene/tilepyramid.h
    ${CMAKE_SOURCE_DIR}/src/scene/tilepyramid.cpp
    ${CMAKE_SOURCE_DIR}/include/scene/scenenavigationcontroller.h
    ${CMAKE_SOURCE_DIR}/src/scene/scenenavigationcontroller.cpp
    ${CMAKE_SOURCE_DIR}/include/map/spatialreferencesystem.h
    ${CMAKE_SOURCE_DIR}/src/map/spatialreferencesystem.cpp)
foreach(_scene_test test_scene_geoframe test_scene_camera test_scene_tiles test_scene_navigation)
    add_swmmvis_gui_test(${_scene_test} ${_scene_test}.cpp ${SWMMVIS_SCENE_MATH_SOURCES})
    target_link_libraries(${_scene_test} PRIVATE GDAL::GDAL)
    target_include_directories(${_scene_test} PRIVATE ${GDAL_INCLUDE_DIRS})
    target_compile_definitions(${_scene_test} PRIVATE
        SCENE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p2/scene")
endforeach()

# 3D globe viewer P2.3: the globe renderer drawn offscreen through QRhi (Metal on macOS), with the
# app's globe shaders and the bundled world tiles. Reports go to tests/output/globe3d/p2/scene/renderer.
add_swmmvis_gui_test(test_globe_renderer test_globe_renderer.cpp ${SWMMVIS_SCENE_MATH_SOURCES}
    ${CMAKE_SOURCE_DIR}/include/scene/globetilegeometry.h
    ${CMAKE_SOURCE_DIR}/include/scene/globerenderer.h
    ${CMAKE_SOURCE_DIR}/src/scene/globerenderer.cpp
    ${CMAKE_SOURCE_DIR}/include/scene/basemaptilesource.h
    ${CMAKE_SOURCE_DIR}/src/scene/basemaptilesource.cpp
    ${CMAKE_SOURCE_DIR}/resources/basemap/world_basemap.qrc)
set_target_properties(test_globe_renderer PROPERTIES AUTORCC ON)
target_link_libraries(test_globe_renderer PRIVATE GDAL::GDAL Qt6::Network Qt6::GuiPrivate)
target_include_directories(test_globe_renderer PRIVATE ${GDAL_INCLUDE_DIRS})
target_compile_definitions(test_globe_renderer PRIVATE
    SCENE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p2/scene")
qt_add_shaders(test_globe_renderer "test_globe_renderer_shaders"
    GLSL "300es,330"
    PREFIX "/scene"
    BASE "${CMAKE_SOURCE_DIR}/src/scene"
    FILES
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.frag)

# 3D globe viewer P2 (2026-12-07): how BasemapTileSource schedules its requests. The tile service is
# a local socket that never answers, so nothing leaves the machine.
add_swmmvis_gui_test(test_basemap_tile_source test_basemap_tile_source.cpp
    ${SWMMVIS_SCENE_MATH_SOURCES}
    ${CMAKE_SOURCE_DIR}/include/scene/globerenderer.h
    ${CMAKE_SOURCE_DIR}/src/scene/globerenderer.cpp
    ${CMAKE_SOURCE_DIR}/include/scene/basemaptilesource.h
    ${CMAKE_SOURCE_DIR}/src/scene/basemaptilesource.cpp
    ${CMAKE_SOURCE_DIR}/resources/basemap/world_basemap.qrc)
set_target_properties(test_basemap_tile_source PROPERTIES AUTORCC ON)
target_link_libraries(test_basemap_tile_source PRIVATE GDAL::GDAL Qt6::Network Qt6::GuiPrivate)
target_include_directories(test_basemap_tile_source PRIVATE ${GDAL_INCLUDE_DIRS})

# 3D globe viewer P2.4: View ▸ Map Renderer swaps the 3D Scene and the 2D Canvas of one document;
# one layer list, undo stack and CRS, the overlays above the scene, and R4's tool rule.
add_swmmvis_gui_test(test_globe_renderer_switch
    test_globe_renderer_switch.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_globe_renderer_switch)

# 3D globe viewer P2.5: the view controls, plan-lock chip, view readout and 3D View commands
# (design spec sections 2, 4, 5 and 9), in light, dark and high contrast.
add_swmmvis_gui_test(test_view_controls
    test_view_controls.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_view_controls)
target_compile_definitions(test_view_controls PRIVATE
    SWMMVIS_GLOBE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p2/p2.5")

# 3D globe viewer P2.6: the map renderer and the 3D camera survive save and reopen (plan R6).
add_swmmvis_gui_test(test_globe_persistence
    test_globe_persistence.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_globe_persistence)
target_compile_definitions(test_globe_persistence PRIVATE
    SWMMVIS_GLOBE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p2/p2.6")

# 3D globe viewer P4a: the model's network on the globe (display only): the snapshots built from
# the layer, and the network pass drawn offscreen (Metal on macOS). Images go to
# tests/output/globe3d/p4/network.
add_swmmvis_gui_test(test_scene_network
    test_scene_network.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_scene_network)
target_compile_definitions(test_scene_network PRIVATE
    SCENE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p4")
qt_add_shaders(test_scene_network "test_scene_network_shaders"
    GLSL "300es,330"
    PREFIX "/scene"
    BASE "${CMAKE_SOURCE_DIR}/src/scene"
    FILES
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_line.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_line.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_marker.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_marker.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_arrow.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_arrow.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_solid.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_solid.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_prism.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_prism.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_layer.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_layer.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/surcharge_cone.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/surcharge_cone.frag)

# 3D globe viewer P5.1: the 2D mesh snapshot built from the results layer (model side): chunks of
# packed vertices at the bed, the quad diagonals flagged, the boundary loops.
add_swmmvis_gui_test(test_scene_mesh
    test_scene_mesh.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_scene_mesh)
target_compile_definitions(test_scene_mesh PRIVATE
    SCENE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p5")
qt_add_shaders(test_scene_mesh "test_scene_mesh_shaders"
    GLSL "300es,330"
    PREFIX "/scene"
    BASE "${CMAKE_SOURCE_DIR}/src/scene"
    FILES
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_field.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/depth_copy.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/depth_copy.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_vertex.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_arrow.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_arrow.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_streak.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_streak.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_marker.frag)

# 3D globe viewer P5.9: the 2D mesh's cost at 1M and 6M cells (gated: GLOBE_MESH_H5 names the
# results file); writes tests/output/globe3d/p5/scale/measure-<folder>.json.
add_swmmvis_gui_test(test_scene_mesh_scale
    test_scene_mesh_scale.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_scene_mesh_scale)
target_compile_definitions(test_scene_mesh_scale PRIVATE
    SCENE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p5")
qt_add_shaders(test_scene_mesh_scale "test_scene_mesh_scale_shaders"
    GLSL "300es,330"
    PREFIX "/scene"
    BASE "${CMAKE_SOURCE_DIR}/src/scene"
    FILES
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_field.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/depth_copy.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/depth_copy.frag)
# R9: the 2D map's renderer draws beside the 3D view (resource paths :/resources/shaders/...).
qt_add_shaders(test_scene_mesh_scale "test_scene_mesh_scale_map_shaders"
    BATCHABLE
    PREFIX "/" BASE "${CMAKE_SOURCE_DIR}"
    FILES
        ${CMAKE_SOURCE_DIR}/resources/shaders/scalarfill.vert
        ${CMAKE_SOURCE_DIR}/resources/shaders/scalarfill.frag
        ${CMAKE_SOURCE_DIR}/resources/shaders/scalarband.vert
        ${CMAKE_SOURCE_DIR}/resources/shaders/scalarband.frag
        ${CMAKE_SOURCE_DIR}/resources/shaders/flowparticle.vert
        ${CMAKE_SOURCE_DIR}/resources/shaders/flowparticle.frag
        ${CMAKE_SOURCE_DIR}/resources/shaders/mapmask.frag)

# Scalability S2: the per-pixel cell locator (MeshPass::setLocator) against the M5 prism decal:
# the locator's cells against the layer's pick, its leaf frames on the globe, its pictures against
# the decal's (cells, strokes, fields, selected edges), the prism switch, and (gated:
# GLOBE_MESH_H5) the frame cost of both at the scale fixtures; writes
# tests/output/globe3d/scale10m/s2/.
add_swmmvis_gui_test(test_scene_mesh_locator
    test_scene_mesh_locator.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_scene_mesh_locator)
target_compile_definitions(test_scene_mesh_locator PRIVATE
    SCENE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/scale10m/s2")
qt_add_shaders(test_scene_mesh_locator "test_scene_mesh_locator_shaders"
    GLSL "300es,330"
    PREFIX "/scene"
    BASE "${CMAKE_SOURCE_DIR}/src/scene"
    FILES
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_field.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_locate.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_locate.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_bed.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_bed_far.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_bed.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/depth_copy.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/depth_copy.frag)
# 4K quads fps (2026-12-15): the locator's ground variant, mesh_locate.frag without its bed mode
# (MeshPass draws it on the ground; SWMMVis builds it the same way).
qt_add_shaders(test_scene_mesh_locator "test_scene_mesh_locator_ground_shader"
    GLSL "300es,330"
    PREFIX "/scene"
    DEFINES LOCATE_GROUND=1
    FILES ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_locate.frag
    OUTPUTS shaders/mesh_locate_ground.frag.qsb)
# Bed fix B-F (2026-12-15): the near leaves' forward paint at the bed.
qt_add_shaders(test_scene_mesh_locator "test_scene_mesh_locator_forward_shaders"
    GLSL "300es,330"
    PREFIX "/scene"
    DEFINES LOCATE_FORWARD=1
    FILES
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_bed.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_locate.frag
    OUTPUTS
        shaders/mesh_bed_forward.vert.qsb
        shaders/mesh_locate_forward.frag.qsb)

# Scalability S3 (2026-12-12): the 2D results' values on the GPU in the fast-surface regime: the
# layer publishes its per-vertex and per-cell values with the frame, the locator shades the depth
# displays from them through a ramp table, a step uploads the values alone, in slices.
add_swmmvis_gui_test(test_scene_mesh_values
    test_scene_mesh_values.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_scene_mesh_values)
target_compile_definitions(test_scene_mesh_values PRIVATE
    SCENE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/scale10m/s3")
qt_add_shaders(test_scene_mesh_values "test_scene_mesh_values_shaders"
    GLSL "300es,330"
    PREFIX "/scene"
    BASE "${CMAKE_SOURCE_DIR}/src/scene"
    FILES
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_field.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_locate.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_locate.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_bed.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_bed_far.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_bed.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/depth_copy.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/depth_copy.frag)
qt_add_shaders(test_scene_mesh_values "test_scene_mesh_values_ground_shader"
    GLSL "300es,330"
    PREFIX "/scene"
    DEFINES LOCATE_GROUND=1
    FILES ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_locate.frag
    OUTPUTS shaders/mesh_locate_ground.frag.qsb)
# Bed fix B-F (2026-12-15): the near leaves' forward paint at the bed.
qt_add_shaders(test_scene_mesh_values "test_scene_mesh_values_forward_shaders"
    GLSL "300es,330"
    PREFIX "/scene"
    DEFINES LOCATE_FORWARD=1
    FILES
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_bed.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_locate.frag
    OUTPUTS
        shaders/mesh_bed_forward.vert.qsb
        shaders/mesh_locate_forward.frag.qsb)

# Scalability S4 (2026-12-12): the 2D mesh at its bed drawn by the locator: the bed's depth from
# the locator's tables (one instanced draw of the leaves' triangles), the cells painted per pixel,
# a bare geometry (no triangles on the GUI thread), the leaves culled by the view; the per-triangle
# bed path kept as the picture oracle; (gated: GLOBE_MESH_H5) the frame cost at the scale fixtures.
add_swmmvis_gui_test(test_scene_mesh_bed
    test_scene_mesh_bed.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_scene_mesh_bed)
target_compile_definitions(test_scene_mesh_bed PRIVATE
    SCENE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/scale10m/s4")
qt_add_shaders(test_scene_mesh_bed "test_scene_mesh_bed_shaders"
    GLSL "300es,330"
    PREFIX "/scene"
    BASE "${CMAKE_SOURCE_DIR}/src/scene"
    FILES
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_field.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_locate.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_locate.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_bed.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_bed_far.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_bed.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/depth_copy.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/depth_copy.frag)
qt_add_shaders(test_scene_mesh_bed "test_scene_mesh_bed_ground_shader"
    GLSL "300es,330"
    PREFIX "/scene"
    DEFINES LOCATE_GROUND=1
    FILES ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_locate.frag
    OUTPUTS shaders/mesh_locate_ground.frag.qsb)
# Bed fix B-F (2026-12-15): the near leaves' forward paint at the bed (SWMMVis builds it alike).
qt_add_shaders(test_scene_mesh_bed "test_scene_mesh_bed_forward_shaders"
    GLSL "300es,330"
    PREFIX "/scene"
    DEFINES LOCATE_FORWARD=1
    FILES
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_bed.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_locate.frag
    OUTPUTS
        shaders/mesh_bed_forward.vert.qsb
        shaders/mesh_locate_forward.frag.qsb)
# Lever B (2026-12-16): the visibility buffer's variants (mesh_bed.vert/.frag write each
# triangle's id, mesh_locate.frag shades from it).
qt_add_shaders(test_scene_mesh_bed "test_scene_mesh_bed_visibility_shaders"
    GLSL "300es,330"
    PREFIX "/scene"
    DEFINES LOCATE_VISIBILITY=1
    FILES
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_bed.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_bed.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_locate.frag
    OUTPUTS
        shaders/mesh_bed_visible.vert.qsb
        shaders/mesh_bed_visible.frag.qsb
        shaders/mesh_locate_visible.frag.qsb)
# Metal sampler binding, depth format (2026-12-19): theDrawsPassMetalsValidation reruns three
# slots in a child, twice, under Metal's API validation: about 40 s under load. Lift the 30 s
# per-function guard.
set_tests_properties(test_scene_mesh_bed PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SWMMVIS_GUI_TEST_DATA=${GUI_TEST_DATA_DIR};QTEST_FUNCTION_TIMEOUT=300000")

# 3D globe viewer P5.7 "true water": the water surface's static snapshot (the display triangles at
# the bed, one planar frame across chunks) and its per-step levels (wet cells' mean level, one ring
# out, the velocity).
add_swmmvis_gui_test(test_scene_water
    test_scene_water.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_scene_water)
target_compile_definitions(test_scene_water PRIVATE
    SCENE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p5")
qt_add_shaders(test_scene_water "test_scene_water_shaders"
    GLSL "300es,330"
    PREFIX "/scene"
    BASE "${CMAKE_SOURCE_DIR}/src/scene"
    FILES
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/depth_copy.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/depth_copy.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_water.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_water.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_gwtable.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_gwtable.frag)

# 3D globe viewer, owner 2026-12-09 (workplans/3D_GLOBE_VIEWER_FULLNESS_EXTRUSION_2026-12-09.md,
# Part A): how full each pipe is, as the Profile Plot draws it: the "Pipe fullness (3D)" row and
# its style, the conduits' floors and crowns, the water levels at the step, the dashed grade line.
add_swmmvis_gui_test(test_scene_fullness
    test_scene_fullness.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_scene_fullness)
target_compile_definitions(test_scene_fullness PRIVATE
    SCENE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p7")
qt_add_shaders(test_scene_fullness "test_scene_fullness_shaders"
    GLSL "300es,330"
    PREFIX "/scene"
    BASE "${CMAKE_SOURCE_DIR}/src/scene"
    FILES
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_line.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_line.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_marker.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_marker.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_arrow.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_arrow.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_solid.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_solid.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_prism.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_prism.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_fill.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_fill.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_layer.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_layer.frag)

# 3D globe viewer, owner 2026-12-09 (workplans/3D_GLOBE_VIEWER_FULLNESS_EXTRUSION_2026-12-09.md,
# Part B): subcatchments extruded to a height that encodes an attribute or a result at the step:
# the Subcatchments symbol's "Extrusion (3D)" fields and editor group, the prisms and their lifts.
add_swmmvis_gui_test(test_scene_extrusion
    test_scene_extrusion.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_scene_extrusion)
target_compile_definitions(test_scene_extrusion PRIVATE
    SCENE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p7")
qt_add_shaders(test_scene_extrusion "test_scene_extrusion_shaders"
    GLSL "300es,330"
    PREFIX "/scene"
    BASE "${CMAKE_SOURCE_DIR}/src/scene"
    FILES
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/extrusion.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/extrusion.frag)

# 3D globe viewer, owner 2026-12-10 (workplans/3D_SCALABILITY_DISPLAY_STORAGE_2026-12-10.md, stream
# W): the subcatchments draped on the ground as a per-pixel decal, fill and outline from one
# geometry (catchmentsnapshot.h), painted on the terrain, the 2D mesh at its bed, or the plane.
add_swmmvis_gui_test(test_scene_catchments
    test_scene_catchments.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_scene_catchments)
target_compile_definitions(test_scene_catchments PRIVATE
    SCENE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/w")
qt_add_shaders(test_scene_catchments "test_scene_catchments_shaders"
    GLSL "300es,330"
    PREFIX "/scene"
    BASE "${CMAKE_SOURCE_DIR}/src/scene"
    FILES
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_cells_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_field.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/depth_copy.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/depth_copy.frag)

# 3D globe viewer, datum round (owner 2026-12-09, workplans/3D_GLOBE_VIEWER_VIEW_TAB_AND_DATUM_
# 2026-12-09.md, A5): LayerMeshBed, the 2D mesh's bed as the HeightField's ground without a terrain,
# read from the 2D results layer (its cells' beds) or the 2D mesh layer (its barycentric bed).
add_swmmvis_gui_test(test_scene_meshbed
    test_scene_meshbed.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_scene_meshbed)

# 3D globe viewer, Phase D, D4 (owner 2026-12-09, workplans/3D_GLOBE_VIEWER_VIEW_TAB_AND_DATUM_
# 2026-12-09.md, "D4 design"): the 2D results' value labels in the 3D view, placed as 2D places
# them (cell and contour labels, the depth isolines' along their lines). Images go to
# tests/output/globe3d/mesh-labels.
add_swmmvis_gui_test(test_scene_meshlabels
    test_scene_meshlabels.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_scene_meshlabels)
target_compile_definitions(test_scene_meshlabels PRIVATE
    SWMMVIS_GLOBE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d")

# Online terrain (2026-12-19): the reader of its lossless WebP tiles against pictures written by
# libwebp (data/lossless_webp/make_fixtures.py), and damaged files.
add_swmmvis_gui_test(test_lossless_webp test_lossless_webp.cpp
    ${CMAKE_SOURCE_DIR}/include/scene/losslesswebp.h
    ${CMAKE_SOURCE_DIR}/src/scene/losslesswebp.cpp)

# 3D globe viewer P3.2: height tiles. TerrainTileSource samples synthetic GeoTIFFs (written to
# tests/output/globe3d/p3/tiles) at a tile's vertices, feathers edges and nodata, probes the pixel
# size and the base height; the renderer lifts the surface by the heights (Metal, offscreen).
add_swmmvis_gui_test(test_terrain_tiles test_terrain_tiles.cpp ${SWMMVIS_SCENE_MATH_SOURCES}
    ${CMAKE_SOURCE_DIR}/include/scene/globetilegeometry.h
    ${CMAKE_SOURCE_DIR}/include/scene/globerenderer.h
    ${CMAKE_SOURCE_DIR}/src/scene/globerenderer.cpp
    ${CMAKE_SOURCE_DIR}/include/scene/terraindisplaymodel.h
    ${CMAKE_SOURCE_DIR}/src/scene/terraindisplaymodel.cpp
    ${CMAKE_SOURCE_DIR}/include/scene/terraintilesource.h
    ${CMAKE_SOURCE_DIR}/src/scene/terraintilesource.cpp
    ${CMAKE_SOURCE_DIR}/include/scene/basemaptilesource.h
    ${CMAKE_SOURCE_DIR}/src/scene/basemaptilesource.cpp
    ${CMAKE_SOURCE_DIR}/include/scene/losslesswebp.h
    ${CMAKE_SOURCE_DIR}/src/scene/losslesswebp.cpp
    ${CMAKE_SOURCE_DIR}/include/mesh/dtmraster.h
    ${CMAKE_SOURCE_DIR}/src/mesh/dtmraster.cpp)
target_link_libraries(test_terrain_tiles PRIVATE GDAL::GDAL Qt6::Network Qt6::GuiPrivate)
target_include_directories(test_terrain_tiles PRIVATE ${GDAL_INCLUDE_DIRS})
target_compile_definitions(test_terrain_tiles PRIVATE
    SCENE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p3/tiles")
qt_add_shaders(test_terrain_tiles "test_terrain_tiles_shaders"
    GLSL "300es,330"
    PREFIX "/scene"
    BASE "${CMAKE_SOURCE_DIR}/src/scene"
    FILES
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.frag)

# 3D globe viewer P3.4: the terrain ray. The camera's picks meet an analytic height field the
# test provides as height tiles; no raster, no GPU. Reports go to tests/output/globe3d/p3/pick.
add_swmmvis_gui_test(test_terrain_pick test_terrain_pick.cpp ${SWMMVIS_SCENE_MATH_SOURCES}
    ${CMAKE_SOURCE_DIR}/include/scene/globerenderer.h)
target_link_libraries(test_terrain_pick PRIVATE GDAL::GDAL Qt6::GuiPrivate)
target_include_directories(test_terrain_pick PRIVATE ${GDAL_INCLUDE_DIRS})
target_compile_definitions(test_terrain_pick PRIVATE
    SCENE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p3/pick")

# 3D globe viewer P3.1: the terrain-display model and its chrome (the view controls' terrain
# popover, the Terrain tab's 3D Display group, the Layers dock's "terrain" tag, save and reopen).
# The real icons are compiled in for the group's rows. Settings and project files go to
# tests/output/globe3d/p3.
add_swmmvis_gui_test(test_terrain_display
    test_terrain_display.cpp
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_terrain_display)
target_compile_definitions(test_terrain_display PRIVATE
    SWMMVIS_GLOBE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p3")
# Its Ground combo case copies a raster that test_hydrothermalgis writes while it runs, so that
# test runs first, and never at the same time.
set_tests_properties(test_terrain_display PROPERTIES FIXTURES_REQUIRED hydrothermal_gis_rasters)

# Online terrain (2026-12-19) as the 3D view's Ground in a real project window: the question, the
# preference, saved projects and the credit, against a tile server on this machine. Projects,
# pictures and settings go to tests/output/globe3d/online.
add_swmmvis_gui_test(test_online_terrain
    test_online_terrain.cpp
    heighttileserver.h
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_online_terrain)
target_compile_definitions(test_online_terrain PRIVATE
    SWMMVIS_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    SWMMVIS_ONLINE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/online")

# Save Online Terrain as Raster (2026-12-19): the file against the 3D ground and the mesher, against
# a tile server on this machine. Rasters and projects go to tests/output/globe3d/online/raster.
add_swmmvis_gui_test(test_online_terrain_raster
    test_online_terrain_raster.cpp
    heighttileserver.h
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_online_terrain_raster)
target_compile_definitions(test_online_terrain_raster PRIVATE
    SWMMVIS_ONLINE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/online")

# 3D globe viewer P3.5: the document's polygon fills and rasters draped on the globe's imagery,
# read from the view's composed tiles in a real project window. Fixtures the test writes go to
# tests/output/globe3d/p3/drape.
add_swmmvis_gui_test(test_terrain_drape
    test_terrain_drape.cpp
    ${CMAKE_SOURCE_DIR}/resources/basemap/world_basemap.qrc # the bundled world under the drapes
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_terrain_drape)
target_compile_definitions(test_terrain_drape PRIVATE
    SWMMVIS_GLOBE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p3")

# 3D globe viewer P4: the network in a real project window's 3D view over a DEM the test writes: a
# pixel maps to the network drawn under it (P4.2, the CPU pick of sub-plan R10) and the labels stand
# over their anchors where the terrain does not hide them (P4.3, R9). Fixtures go to
# tests/output/globe3d/p4/view.
add_swmmvis_gui_test(test_globe_network_view
    test_globe_network_view.cpp
    ${CMAKE_SOURCE_DIR}/resources/basemap/world_basemap.qrc # the bundled world under the terrain
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_globe_network_view)
target_compile_definitions(test_globe_network_view PRIVATE
    SWMMVIS_GLOBE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p4")

# 3D globe viewer P5.3: a 2D results layer in a real project window's 3D view (the fixture
# tests/gui/data/globe3d_mesh, written by tests/tools/make_synthetic_2d_project.py): the view
# builds the mesh, its colors and the terrain mask, a step recolors, hiding removes.
add_swmmvis_gui_test(test_globe_mesh_view
    test_globe_mesh_view.cpp
    ${CMAKE_SOURCE_DIR}/resources/basemap/world_basemap.qrc
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_globe_mesh_view)
target_compile_definitions(test_globe_mesh_view PRIVATE
    SWMMVIS_GLOBE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p5")
# The row-toggle cases toggle every checkable tree row, waiting for each view to follow.
set_tests_properties(test_globe_mesh_view PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SWMMVIS_GUI_TEST_DATA=${GUI_TEST_DATA_DIR};QTEST_FUNCTION_TIMEOUT=300000")
# Alone it takes about four minutes (227 s on 2026-12-24), longer beside other tests.
set_tests_properties(test_globe_mesh_view PROPERTIES TIMEOUT 900)

# Particle Tracer (PARTICLE_TRACER_PLAN_2026-12-09.md, 3D): a particle trace layer's markers in
# the 3D view, on the water or the bed as its 3D style options ask; outputs in
# tests/output/globe3d/particles.
add_swmmvis_gui_test(test_globe_particle_view
    test_globe_particle_view.cpp
    ${CMAKE_SOURCE_DIR}/resources/basemap/world_basemap.qrc
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_globe_particle_view)
target_compile_definitions(test_globe_particle_view PRIVATE
    SWMMVIS_GLOBE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/particles")
# ParticlePass drawn on a device: the renderer's own, the particles', the release geometry's and
# the concentration's.
qt_add_shaders(test_globe_particle_view "test_globe_particle_view_shaders"
    GLSL "300es,330"
    PREFIX "/scene"
    BASE "${CMAKE_SOURCE_DIR}/src/scene"
    FILES
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_vertex.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_marker.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_streak.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/mesh_streak.frag
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/particle_cells.vert
        ${CMAKE_SOURCE_DIR}/src/scene/shaders/particle_cells.frag)

# 3D globe viewer P2.7 fidelity: the real main window's 3D view in the mocks' states, captured on
# the native display for review. Labeled "capture", so the gui suite (-L gui) never runs it:
#   QT_QPA_PLATFORM=cocoa ctest --test-dir build/release -R globe3d_fidelity_capture
add_swmmvis_gui_test(globe3d_fidelity_capture
    globe3d_fidelity_capture.cpp
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc # real icons in the captures
    ${CMAKE_SOURCE_DIR}/resources/basemap/world_basemap.qrc # the bundled world tiles
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(globe3d_fidelity_capture)
target_compile_definitions(globe3d_fidelity_capture PRIVATE
    SWMMVIS_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    SWMMVIS_GLOBE_FIDELITY_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p2/fidelity")
set_tests_properties(globe3d_fidelity_capture PROPERTIES LABELS "capture" TIMEOUT 600)

# 3D globe viewer P2.7 measurements (P2 sub-plan section 5, item 5): frame ms at orbit, regional and
# site range, the first frame of the globe and its basemap, tile requests per orbit gesture. Real
# main window on the native display; labeled "capture". Run through
# tests/output/globe3d/p2/measure/run_measure.sh (one model per launch).
add_swmmvis_gui_test(globe3d_measure
    globe3d_measure.cpp
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
    ${CMAKE_SOURCE_DIR}/resources/basemap/world_basemap.qrc
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(globe3d_measure)
target_compile_definitions(globe3d_measure PRIVATE
    SWMMVIS_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    SWMMVIS_GLOBE_MEASURE_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/p2/measure")
set_tests_properties(globe3d_measure PROPERTIES LABELS "capture" TIMEOUT 900)

# Online terrain (2026-12-19) against the real service: places, heights and frame times. It uses the
# internet, so it is labeled "capture" and only runs when asked for:
#   QT_QPA_PLATFORM=cocoa ctest --test-dir build -R online_terrain_live_check
add_swmmvis_gui_test(online_terrain_live_check
    online_terrain_live_check.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(online_terrain_live_check)
target_compile_definitions(online_terrain_live_check PRIVATE
    SWMMVIS_ONLINE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/online")
set_tests_properties(online_terrain_live_check PROPERTIES LABELS "capture" TIMEOUT 600)

# These draw the real scene and map: the app's globe and 2D shaders, as SWMMVis compiles them.
foreach(capture globe3d_fidelity_capture globe3d_measure online_terrain_live_check)
    qt_add_shaders(${capture} "${capture}_globe_shaders"
        GLSL "300es,330"
        PREFIX "/scene"
        BASE "${CMAKE_SOURCE_DIR}/src/scene"
        FILES
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.vert
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile.frag
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.vert
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_tile_decal.frag
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.vert
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/globe_sky.frag
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_line.vert
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_line.frag
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_marker.vert
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_marker.frag
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_arrow.vert
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_arrow.frag
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_solid.vert
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_solid.frag
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_prism.vert
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_prism.frag
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_layer.vert
            ${CMAKE_SOURCE_DIR}/src/scene/shaders/network_layer.frag)
    qt_add_shaders(${capture} "${capture}_map_shaders"
        BATCHABLE
        PREFIX "/" BASE "${CMAKE_SOURCE_DIR}"
        FILES
            ${CMAKE_SOURCE_DIR}/resources/shaders/scalarfill.vert
            ${CMAKE_SOURCE_DIR}/resources/shaders/scalarfill.frag
            ${CMAKE_SOURCE_DIR}/resources/shaders/scalarband.vert
            ${CMAKE_SOURCE_DIR}/resources/shaders/scalarband.frag
            ${CMAKE_SOURCE_DIR}/resources/shaders/flowparticle.vert
            ${CMAKE_SOURCE_DIR}/resources/shaders/flowparticle.frag
            ${CMAKE_SOURCE_DIR}/resources/shaders/mapmask.frag)
endforeach()

# Registry rename must not duplicate the object in the engine, and snow-pack
# parameters must survive save/reload. Both were live data-corruption bugs:
# rename() never told the engine, so saveToEngine re-ADDED the object under the
# new name; and SnowpackProvider carried no parameters at all.
add_swmmvis_gui_test(test_registry_rename
    test_registry_rename.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_registry_rename)

# The pre-run auto-save gate: SWMMVis::onRunSimulation only saves when
# hasChanges() is true and SimulationRunner then re-opens the .inp from disk,
# so an engine mutation that never reaches SWMMModelLayer::modelEdited() is
# silently dropped from the run. Drives the real layer + project window.
add_swmmvis_gui_test(test_dirtytracking_run
    test_dirtytracking_run.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_dirtytracking_run)

# Control-rule identity (tutorial bug report, 2026-10-17): a body without its
# RULE header, or a name with spaces, must be refused with the engine untouched
# instead of desynchronizing the registry from the engine; a retyped header is
# a rename on both sides. Drives the real layer over the typed-selection fixture.
add_swmmvis_gui_test(test_control_rule_apply
    test_control_rule_apply.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_control_rule_apply)

# Tutorial bug report (2026-10-17), Phase 2: terrain link offsets are depths,
# the saved map extent survives reopen resizes, and restoring a sidecar with
# text layers leaves the project clean.
add_swmmvis_gui_test(test_tutorial_phase2
    test_tutorial_phase2.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_tutorial_phase2)

# Save must skip the (O(nVerts x nTris)) mesh re-push when nothing edited the
# mesh, without dropping mesh data — and must still push once anything does.
add_swmmvis_gui_test(test_meshsavedirty
    test_meshsavedirty.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshsavedirty)

# Browse-and-load of an existing .2dm (SWMMVisProjectWindow::importMeshFileAsync).
# A mesh could previously only reach a model by already sitting next to its
# .inp. Guards the staging copy, the active-external-mesh adoption the save
# path retargets [2D_MESH_FILE] at, the engine MESH_FILE mirror, cleanup of
# the copy after a rejected file, and the no-clobber name-collision path.
add_swmmvis_gui_test(test_meshimport
    test_meshimport.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshimport)

# 2D results layer placement (issue #155) plus the earlier viz-refinement pins:
# edge dedup, live scrub vs follow-live, peak-frame depth == max envelope,
# velocity false without flux. Drives the real SWMM2DResultsLayer (QTEST_MAIN,
# offscreen QPA like every other gui test).
add_swmmvis_gui_test(test_2dresults_vizfixes
    test_2dresults_vizfixes.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_2dresults_vizfixes)
# GPU filled contours on the fast vertex surface (ScalarBandMaterial) draw only with
# their compiled shaders; the opt-in GPU captures need them in this binary.
qt_add_shaders(test_2dresults_vizfixes "vizfixes_test_shaders"
    BATCHABLE
    PREFIX "/" BASE "${CMAKE_SOURCE_DIR}"
    FILES
        ${CMAKE_SOURCE_DIR}/resources/shaders/scalarband.vert
        ${CMAKE_SOURCE_DIR}/resources/shaders/scalarband.frag)

# Live 2D ticks must cost O(1) each: one timeRangeChanged + one frame load per
# tick (coalesced), an incremental max-depth envelope, a history cap that thins
# 2:1, and a per-cell depth read — the fixes for the live profile plots
# hanging the UI (plan WP2). Drives the real SWMM2DResultsLayer + EngineMesh2DSource.
add_swmmvis_gui_test(test_live2d_coalesce
    test_live2d_coalesce.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_live2d_coalesce)

# Multi-series plots resolve each series once per rebuild / live tick, and the
# 2D adapter reads each frame once for all selected cells, matching the
# per-series path (workplans/RAINFALL_2D_AND_PLOTTING_PLAN_2026-09-25.md §3–4).
# Drives the real ComparisonPlotDialog + SWMM2DResultsLayer + Mesh2DRunLayer.
add_swmmvis_gui_test(test_plot_batch_counts
    test_plot_batch_counts.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_plot_batch_counts)

# 2D catalog variables (groundwater terms, infiltration, 2D species) as cell
# time series (PLOTTABLE_RESULT_SERIES_PLAN_2026-10-02.md, Phase C).
add_swmmvis_gui_test(test_mesh2d_variable_series
    test_mesh2d_variable_series.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_mesh2d_variable_series)
# V3/V4: the saved-run case writes its .h5 fixture beside the GW results tests'.
target_compile_definitions(test_mesh2d_variable_series PRIVATE
    GW_RESULTS_TEST_OUTPUT="${GW_RESULTS_TEST_OUTPUT_DIR}")

# The mesh-generation dialog's Quality tab (MESH_OVERHAUL_PLAN_2026-09-29.md
# §3): three groups, eleven controls, seeded from the 2D Defaults page. Needs
# the full app: the dialog takes a live SWMMVisProjectWindow.
add_swmmvis_gui_test(test_meshqualitydialog
    test_meshqualitydialog.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshqualitydialog)

# Mesh-generation dialog seeds (2026-09-11 defaults): nodes as vertices at
# rim elevation with the minimum separation on, thinning 0.75 / 1 pass, and
# the Poisson-disk spacing on at 15 m rounded to whole model units (49 ft).
# Needs the full app: the dialog takes a live SWMMVisProjectWindow.
add_swmmvis_gui_test(test_meshdialog_seeds
    test_meshdialog_seeds.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshdialog_seeds)

# The mesh layers table (mesh zones plan phase 4): the recipe model, size zones
# reaching and capping the mesh, river rows, the draw-zone button, and pipeline
# inputs from projects saved before the table (old options must give the same
# inputs, and so must closing and reopening the dialog). Records and a cell CSV
# go to tests/output for review.
add_swmmvis_gui_test(test_meshrecipe
    test_meshrecipe.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshrecipe)
set_tests_properties(test_meshrecipe PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SWMMVIS_GUI_TEST_DATA=${GUI_TEST_DATA_DIR};QTEST_FUNCTION_TIMEOUT=60000;SWMMVIS_MESH_RECIPE_OUTPUT=${CMAKE_SOURCE_DIR}/tests/output/mesh_zones_2026-12/phase4")

# The meshing panel (mesh zones plan phase 5): every control of the earlier dialog
# is reachable on the new pages. Control lists go to tests/output for review.
add_swmmvis_gui_test(test_meshpanel
    test_meshpanel.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshpanel)
set_tests_properties(test_meshpanel PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SWMMVIS_GUI_TEST_DATA=${GUI_TEST_DATA_DIR};QTEST_FUNCTION_TIMEOUT=120000;SWMMVIS_MESH_PANEL_OUTPUT=${CMAKE_SOURCE_DIR}/tests/output/mesh_zones_2026-12/phase5")

# Feature layers are REACHABLE from the real main window (§6.2). Catalog and
# ribbon tests run against synthetic rigs, so only a real SWMMVis catches the
# case where the whole stack compiles but nothing constructs it.
add_swmmvis_gui_test(test_featurelayer_hostwiring
    test_featurelayer_hostwiring.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_featurelayer_hostwiring)

# Standard component execution through the shipping main-window controller.
add_swmmvis_gui_test(test_component_execution_window
    test_component_execution_window.cpp
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_component_execution_window)

# Ribbon organization on the real main window (process-aware editing plan,
# Phase 1): one face per command, Quick Access, contextual Animation, stack
# budgets, and catalog tab fields that match the mounted placement.
add_swmmvis_gui_test(test_ribbon_organization
    test_ribbon_organization.cpp
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc # real icons: widths must match the app
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_ribbon_organization)

# Spatial rain-gage assignment against a real engine-loaded model. Guards the
# un-located-gage trap (engine says (0,0); the display cache invents a position)
# and the mediated write that lets a bulk assignment refresh the views.
add_swmmvis_gui_test(test_gageassignintegration
    test_gageassignintegration.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_gageassignintegration)

# Assign Rain Gages performance harness
# (workplans/RAINGAGE_ASSIGNMENT_PERF_AND_RDII_PLAN_2026-10-02.md). Drives the
# real dialog on a synthetic deck; small cases by default, the 10k cases with
# SWMMVIS_GAGE_PERF_SCALE=full. Timings append to tests/output/gageassign_perf.
add_swmmvis_gui_test(test_gageassignperf
    test_gageassignperf.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_gageassignperf)
set_tests_properties(test_gageassignperf PROPERTIES
    TIMEOUT 7200
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SWMMVIS_GUI_TEST_DATA=${GUI_TEST_DATA_DIR};SWMMVIS_GAGE_PERF_OUT=${CMAKE_SOURCE_DIR}/tests/output/gageassign_perf;QTEST_FUNCTION_TIMEOUT=7200000")

# Assign Rain Gages apply path — one undo step / one refresh, generated series
# keep source timestamps, undo leaves no orphan gages or tables.
add_swmmvis_gui_test(test_gageassignapply
    test_gageassignapply.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_gageassignapply)

# RDII rain-gage assignment — unit-hydrograph group splits, idempotent re-run,
# exact undo/redo, partial runs never move out-of-scope nodes.
add_swmmvis_gui_test(test_gageassignrdii
    test_gageassignrdii.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_gageassignrdii)

# A canvas CRS change (render-only, reproject, undo/redo) re-frames the view in
# the new CRS as part of the same undo step.
add_swmmvis_gui_test(test_crschangeview
    test_crschangeview.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_crschangeview)

# identifyByName / nodeIndex / linkIndex became hash lookups instead of linear
# scans (a 13 KB .oswp restore cost 22 s on a 122k-link model). The hashes must
# reproduce the scans' kind precedence exactly — reusing the existing
# single-keyed m_nameToSoa would have flipped subcatchment/gage collisions.
add_swmmvis_gui_test(test_namelookup_precedence
    test_namelookup_precedence.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_namelookup_precedence)

# The map scene must stay out of the platform accessibility tree. Exposing one
# QGraphicsItem per network element let macOS mint ~94 million
# QMacAccessibilityElement wrappers (4.5 GB) as it re-walked the tree on window
# activation -- i.e. every tab switch.
add_swmmvis_gui_test(test_a11y_scene_exposure
    test_a11y_scene_exposure.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_a11y_scene_exposure)

# A few corrupt coordinates must not collapse the link spatial index. West
# Whiteland 2024 has 10 junctions ~40,000,000 units out, which stretched the
# grid extent until the whole real network fitted in one cell and every query
# became a linear scan over 281,049 links.
add_swmmvis_gui_test(test_linkgrid_outliers
    test_linkgrid_outliers.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_linkgrid_outliers)

# Mesh Tiled LOD plan Phase 0 — rendering-perf baseline harness. Self-skips
# when tests/perf-data/mesh/ has no generated fixtures (they are gitignored;
# see the README there), so it is a fast no-op on CI. The 5M-triangle rows
# legitimately take minutes when the fixtures ARE present, hence the raised
# per-function and ctest timeouts.
add_swmmvis_gui_test(test_meshperf_baseline
    test_meshperf_baseline.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshperf_baseline)
set_tests_properties(test_meshperf_baseline PROPERTIES
    TIMEOUT 3600
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SWMMVIS_GUI_TEST_DATA=${GUI_TEST_DATA_DIR};SWMMVIS_MESH_PERF_DIR=${CMAKE_SOURCE_DIR}/tests/perf-data/mesh;QTEST_FUNCTION_TIMEOUT=1800000")

# Attribute Table performance harness. Deliberately does NOT set
# SWMMVIS_ATTR_PERF_INP — the all-pipes fixtures live outside the repo, so
# the developer names one per run and the test self-skips otherwise (a fast
# no-op on CI). Same raised timeouts as the mesh harness: a 500k-object
# category legitimately takes minutes on the pre-fix code.
add_swmmvis_gui_test(test_attrtableperf_baseline
    test_attrtableperf_baseline.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_attrtableperf_baseline)
set_tests_properties(test_attrtableperf_baseline PROPERTIES
    TIMEOUT 3600
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SWMMVIS_GUI_TEST_DATA=${GUI_TEST_DATA_DIR};SWMMVIS_ATTR_PERF_OUT=${CMAKE_SOURCE_DIR}/tests/output/attrtable_perf;QTEST_FUNCTION_TIMEOUT=1800000")

# Mesh Tiled LOD plan Phase 1 — QsgMeshEnabled preference, the mesh layer's
# qsgOwnsRendering CPU-paint gate, async worker-build equivalence, and
# QPainter-vs-QSG parity screenshots (written to tests/output/mesh_qsg_parity).
add_swmmvis_gui_test(test_meshasyncload
    test_meshasyncload.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshasyncload)

# Boundary-edge graph on the layer (Ctrl-click shortest-path edge selection):
# slots agree with isBoundaryEdge(), paths take the short arc, and a
# progressive load defers the build until sceneGeometryReady().
add_swmmvis_gui_test(test_meshboundarypath
    test_meshboundarypath.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshboundarypath)

# Undoable per-vertex / per-edge mesh attribute commands (ids 45 / 46) and the
# push helpers every editing surface funnels through — snapshot fidelity for the
# interdependent coupling + BC fields, and the interior-edge conveyance mirror
# under undo. Needs the real SWMM2DMeshLayer, hence the full-app link.
add_swmmvis_gui_test(test_meshcommands_vertex_edge
    test_meshcommands_vertex_edge.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshcommands_vertex_edge)

# Mesh boundary editing through Properties and the table — single-edge hydration after a bulk
# assign, mixed-selection placeholders, and the display-refresh-never-writes
# contract (unblocked combos used to bulk-overwrite the selection on mere
# selection change). First test to instantiate MeshEditingToolbar.
add_swmmvis_gui_test(test_mesheditingtoolbar_bc
    test_mesheditingtoolbar_bc.cpp
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc # real icons: themed-glyph check
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_mesheditingtoolbar_bc)

# The Layers dock and the Terrain toolbar outlive the project window whose
# canvas they are bound to. Both held it as a raw pointer and disconnected
# from it on the next rebind — a use-after-free that segfaulted in
# QObject::disconnect (crash reports 2026-09-04 / 2026-09-05). Deletes the
# bound canvas and rebinds; dies on the unfixed tree.
add_swmmvis_gui_test(test_layertree_canvas_rebind
    test_layertree_canvas_rebind.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_layertree_canvas_rebind)

# Layer-tree reordering (Slice LTR-2026-09-19): category / layer / sublayer
# drag-drop through the model's mime contract, the context-menu move paths,
# the grouped-stack invariant kept by MapCanvas::addLayer, the saved-order
# restore, and undo/redo for all of them. Real MapCanvas + real layers,
# hence the full-app link (same as the rebind test above).
add_swmmvis_gui_test(test_layertree_reorder
    test_layertree_reorder.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    # The sublayer-row icons it checks (sublayerRowsShowWhatTheyDraw).
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
swmmvis_link_full_app_deps(test_layertree_reorder)

# GIS vector layers populate the FULL feature set (the scene culls per
# frame) — the partially-visible-polygons-vanish regression fence — plus
# the OpenSWMMVisScene removal branch for VectorPolygonPathItem. Needs
# GDAL to synthesize its GPKG fixture, hence the full-app link.
add_swmmvis_gui_test(test_gisvectorpopulate
    test_gisvectorpopulate.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_gisvectorpopulate)

# GIS raster layers adopt the CRS their file declares and reproject onto a
# canvas in a different CRS. The raster warp path was never affected by the
# vector transform-lifecycle defect, but nothing covered raster CRS at all.
# Needs GDAL to synthesize its GeoTIFF fixture, hence the full-app link.
add_swmmvis_gui_test(test_gisrastercrs
    test_gisrastercrs.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_gisrastercrs)

# Raster symbology end-to-end: default renderer per dataset (color table →
# Paletted, ≥3 Byte bands → RGB, else Graduated), per-band stats / sampling,
# classified tile rendering + cache invalidation, RGB ↔ single-band switch,
# StyleFileIO / .oswp style-block round-trips (dialog Cancel), and the
# Symbology-tab RasterSymbologyPanel. Synthesizes its GeoTIFF fixtures with
# GDAL under tests/output/raster_style, hence the full-app link.
add_swmmvis_gui_test(test_rasterstyle_roundtrip
    test_rasterstyle_roundtrip.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_rasterstyle_roundtrip)

# GIS feature layers ↔ SelectionManager ↔ Attribute Table, both directions
# (SVBC round B): the GisObjectRef codec, the GisSelectionBridge, the
# panel's gis branch pair with its FID display column, precise rubber-band
# hits, and the no-bounce guarantee.
add_swmmvis_gui_test(test_gisselectionsync
    test_gisselectionsync.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_gisselectionsync)

# Project publication/restart tests are QtCore-only and run real child processes.
add_executable(test_projectsaveoutputs test_projectsaveoutputs.cpp)
set_target_properties(test_projectsaveoutputs PROPERTIES AUTOMOC ON)
target_include_directories(test_projectsaveoutputs PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(test_projectsaveoutputs PRIVATE Qt6::Core Qt6::Test)
target_compile_definitions(test_projectsaveoutputs PRIVATE
    SAVE_RECOVERY_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data/save_recovery_out")
add_test(NAME test_projectsaveoutputs COMMAND test_projectsaveoutputs)
set_tests_properties(test_projectsaveoutputs PROPERTIES LABELS "gui")

# W1: disposable read-only parse of the complete prepared built-in save.
add_swmmvis_gui_test(test_projectsavevalidation
    test_projectsavevalidation.cpp
)

# Save-time engine warnings reach the GUI (engine 7d43a1ff's other half).
# The writer's "embedded [REACTION_*] sections are lost from this save"
# notice now lands in ctx.warnings; these gates pin that saveAs() captures
# the delta across the write and emits saveCompletedWithEngineWarnings, that
# a clean save stays silent, and that consecutive saves report per-save
# deltas rather than the cumulative history.
add_swmmvis_gui_test(test_savewarnings
    test_savewarnings.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_savewarnings)

# Actual terrain worker: fresh/cached DEM samples must reach quad sizing.
add_swmmvis_gui_test(test_meshterrainpipeline
    test_meshterrainpipeline.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshterrainpipeline)
# The container harness exported SWMMVIS_TERRAIN_PIPELINE_OUTPUT; several
# cases use it without a fallback, so the Mac registration must set it too
# (CLAUDE.md §4.1 — a reviewable location, not a temp dir).
set_tests_properties(test_meshterrainpipeline PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SWMMVIS_GUI_TEST_DATA=${GUI_TEST_DATA_DIR};QTEST_FUNCTION_TIMEOUT=30000;SWMMVIS_TERRAIN_PIPELINE_OUTPUT=${CMAKE_SOURCE_DIR}/tests/output/mesh_overhaul_2026-09/terrain_pipeline")

# Mesh overhaul Phase 7 — the Bellinge acceptance harness
# (MESH_OVERHAUL_PLAN_2026-09-29.md §6). Self-skips unless
# SWMMVIS_MESH_OVERHAUL_BELLINGE=1: a full pass generates the ~1M-cell run
# four times for the thread-count determinism gate.
add_swmmvis_gui_test(test_mesh_overhaul_bellinge
    test_mesh_overhaul_bellinge.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_mesh_overhaul_bellinge)
target_compile_definitions(test_mesh_overhaul_bellinge PRIVATE
    SWMMVIS_MESH_OVERHAUL_REPO_DIR="${CMAKE_SOURCE_DIR}"
    SWMMVIS_MESH_OVERHAUL_OUT_DIR="${CMAKE_SOURCE_DIR}/tests/output/mesh_overhaul_2026-09/bellinge")
set_tests_properties(test_mesh_overhaul_bellinge PROPERTIES
    TIMEOUT 3600
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SWMMVIS_GUI_TEST_DATA=${GUI_TEST_DATA_DIR};QTEST_FUNCTION_TIMEOUT=3500000")

# Mesh overhaul Phase 7 step 4 — engine round trip on new-generator meshes
# (lake at rest exact + Bellinge storm continuity). Self-skips unless
# SWMMVIS_MESH_OVERHAUL_ENGINE=1; the storm case needs the Bellinge
# harness's mesh_B.2dm first.
add_swmmvis_gui_test(test_mesh_overhaul_engine
    test_mesh_overhaul_engine.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_mesh_overhaul_engine)
target_compile_definitions(test_mesh_overhaul_engine PRIVATE
    SWMMVIS_MESH_OVERHAUL_REPO_DIR="${CMAKE_SOURCE_DIR}"
    SWMMVIS_MESH_OVERHAUL_OUT_DIR="${CMAKE_SOURCE_DIR}/tests/output/mesh_overhaul_2026-09")
set_tests_properties(test_mesh_overhaul_engine PROPERTIES
    TIMEOUT 25200
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SWMMVIS_GUI_TEST_DATA=${GUI_TEST_DATA_DIR};QTEST_FUNCTION_TIMEOUT=25000000")

# 2D AMR release 1 (G′1) — the hierarchical refinement helper over the engine's
# refinement forest: conforming closure, inherited attributes, midpoints from the
# terrain, [2D_REFINEMENT] rows, and the written tree validating in the engine.
add_swmmvis_gui_test(test_meshhierarchicalrefinement
    test_meshhierarchicalrefinement.cpp
    ${CMAKE_SOURCE_DIR}/src/mesh/meshhierarchicalrefinement.cpp
    ${CMAKE_SOURCE_DIR}/include/mesh/meshhierarchicalrefinement.h
    ${meshkit_SOURCE_DIR}/src/mesh/inpmeshwriter.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/inpmeshreader.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshbctype.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/inpmeshreader.h
    ${meshkit_SOURCE_DIR}/include/mesh/inpmeshwriter.h
    ${meshkit_SOURCE_DIR}/include/mesh/meshbctype.h
    ${meshkit_SOURCE_DIR}/include/mesh/meshresult.h
    ${meshkit_SOURCE_DIR}/include/mesh/meshinfil.h
)
set_tests_properties(test_meshhierarchicalrefinement PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SWMMVIS_GUI_TEST_DATA=${GUI_TEST_DATA_DIR};QTEST_FUNCTION_TIMEOUT=60000;SWMMVIS_AMR_MESHER_OUTPUT=${CMAKE_SOURCE_DIR}/tests/output/amr_mesher_2026-12-19")

# The same mode through the dialog's pipeline on a DEM: level 0 is the plain mesh
# at the same size, every midpoint is the DEM's sample, the tree validates in the engine.
# With SWMMVIS_AMR_BELLINGE=1 it also remeshes Bellinge (minutes) and validates that.
add_swmmvis_gui_test(test_meshhierarchicalpipeline
    test_meshhierarchicalpipeline.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshhierarchicalpipeline)
set_tests_properties(test_meshhierarchicalpipeline PROPERTIES
    TIMEOUT 1800
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SWMMVIS_GUI_TEST_DATA=${GUI_TEST_DATA_DIR};QTEST_FUNCTION_TIMEOUT=1500000;SWMMVIS_AMR_MESHER_OUTPUT=${CMAKE_SOURCE_DIR}/tests/output/amr_mesher_2026-12-19;SWMMVIS_AMR_REPO_DIR=${CMAKE_SOURCE_DIR}")

# [OPTIONS] CRS is the coordinate system of record: the .inp's CRS beats the
# .oswp sidecar's on open, and the layer's assigned CRS is written on save
# (a canvas reprojection used to leave the OLD CRS over the NEW coordinates).
add_swmmvis_gui_test(test_crs_inp_roundtrip
    test_crs_inp_roundtrip.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_crs_inp_roundtrip)

# Phase GG0 — per-cell 2D infiltration. The two gates that discriminate:
# undo of an assignment over an INHERITING cell must restore inheritance (not a
# materialized copy that silently stops tracking its region), and every
# [2D_INFILTRATION*] section must survive repeated saves through the strip-list
# + patchAttributeSections() path that discards anything it does not re-emit.
add_swmmvis_gui_test(test_meshinfil
    test_meshinfil.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshinfil)
set_property(TEST test_meshinfil APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_MESH_ASSIGN_TEST_OUTPUT=${CMAKE_SOURCE_DIR}/tests/gui/data/output_meshattributeassign")

# Assign 2D Cell Data dialog (redesign 2026-12-01): Source first, one page per
# mode, parameter columns named after the method in use, and the explicit
# "Leave unchanged" / "None (no infiltration)" choice for unmatched keys. The
# gate that discriminates: a None lookup row must reach the mesh as an explicit
# NONE override instead of being dropped as "no data".
add_swmmvis_gui_test(test_meshattributeassigndialog
    test_meshattributeassigndialog.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshattributeassigndialog)
set_property(TEST test_meshattributeassigndialog APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_MESH_ASSIGN_TEST_OUTPUT=${CMAKE_SOURCE_DIR}/tests/gui/data/output_meshattributeassign")

# Attribute Table's 2D mesh source — row identity (interior edges collapse to
# one row), read-only derived columns, edit → layer → single-row dataChanged,
# and the deferred-geometry gate on the Edges view.
add_swmmvis_gui_test(test_meshattributetable
    test_meshattributetable.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshattributetable)

add_swmmvis_gui_test(test_attributenulls
    test_attributenulls.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_attributenulls)

add_swmmvis_gui_test(test_profile_lid_model
    test_profile_lid_model.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc)
swmmvis_link_full_app_deps(test_profile_lid_model)
# The live simulation case permits 600 seconds for the run itself.
set_property(TEST test_profile_lid_model APPEND PROPERTY ENVIRONMENT_MODIFICATION
    "QTEST_FUNCTION_TIMEOUT=set:660000")
set_tests_properties(test_profile_lid_model PROPERTIES TIMEOUT 900)


# Stale-render invalidation — vertex-Z edits must invalidate the renderer's
# geomRevision-keyed shading caches, and layer changes must advance the
# renderer content revision MapCanvas polls to regrab its framebuffer.
add_swmmvis_gui_test(test_render_invalidation
    test_render_invalidation.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_render_invalidation)

# Attribute Table column schema — the per-category ColumnSpec contract.
# Guards the conduit cross-section block (XSection compound cell, inline
# Geom 1-4, Barrels) against dropping out of the schema or re-acquiring the
# per-shape edit lock, that the post-run dynamics columns stay a contiguous
# read-only suffix, and that the engine-backed attribute coverage
# (conduit Slope, subcatchment Tag, storage exfiltration, outfall RouteTo)
# is actually surfaced.
add_swmmvis_gui_test(test_attributetableschema
    test_attributetableschema.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_attributetableschema)

# Link endpoint (From/To Node) edits made from the Properties dock with the
# Attribute Table, Object Browser, Section View, SelectionManager, undo stack
# and QSG renderer attached the way SWMMVis attaches them — the synchronous
# fan-out a bare-panel test never exercises.
add_swmmvis_gui_test(test_linkendpointproperties
    test_linkendpointproperties.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_linkendpointproperties)

# A reference picked in the single-object Properties grid reaches the engine and
# the saved model without the user first moving to another row.
add_swmmvis_gui_test(test_propertypickercommit
    test_propertypickercommit.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_propertypickercommit)

# The chooser opens from each place a conduit's Culvert Code is edited: Properties (one conduit
# and a multi-selection), the Attribute Table cell and its Apply Value; OK writes, Cancel does not.
add_swmmvis_gui_test(test_culvertcodeentrypoints
    test_culvertcodeentrypoints.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_culvertcodeentrypoints)
target_compile_definitions(test_culvertcodeentrypoints PRIVATE
    CULVERT_ENTRY_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/culvert_editor_2026-12-06/s3-entry"
    CULVERT_ENTRY_FIXTURE="${CMAKE_SOURCE_DIR}/tests/gui/data/typed_selection_fixture.inp")

# Custom editors open in the Properties grid fit their row under the app theme, and the
# cross-section editor opens at a usable size that it keeps between openings.
add_swmmvis_gui_test(test_property_cell_editors_fit
    test_property_cell_editors_fit.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_property_cell_editors_fit)

add_swmmvis_gui_test(test_subcatchqualitybulk
    test_subcatchqualitybulk.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_subcatchqualitybulk)

add_swmmvis_gui_test(test_groundwaterexchangebulk
    test_groundwaterexchangebulk.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_groundwaterexchangebulk)

add_swmmvis_gui_test(test_usagebulk
    test_usagebulk.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_usagebulk)

add_swmmvis_gui_test(test_datafamilybulk
    test_datafamilybulk.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_datafamilybulk)

add_swmmvis_gui_test(test_patterntransectbulk
    test_patterntransectbulk.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_patterntransectbulk)

# Review E-08: registry-backed list models announce row changes while the rows change.
add_swmmvis_gui_test(test_registrylistmodels
    test_registrylistmodels.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_registrylistmodels)
target_compile_definitions(test_registrylistmodels PRIVATE
    SWMMVIS_REVIEW_OUTPUT_DIR="${CMAKE_SOURCE_DIR}/tests/output/gui_review_2026-11-13")

add_swmmvis_gui_test(test_landuse_unified_editor
    test_landuse_unified_editor.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_landuse_unified_editor)

add_swmmvis_gui_test(test_remainingdatabulk
    test_remainingdatabulk.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_remainingdatabulk)

add_swmmvis_gui_test(test_lidsnowpackbulk
    test_lidsnowpackbulk.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_lidsnowpackbulk)

add_swmmvis_gui_test(test_inheritedpropertybulk
    test_inheritedpropertybulk.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_inheritedpropertybulk)

add_swmmvis_gui_test(test_regulatorbulk
    test_regulatorbulk.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_regulatorbulk)

# Issue #15 Phase 5a — POLYGON conduits across the GUI: the shape table, the Properties cell,
# the Attribute Table, the link editor, the Section View, the profile depth and Save. The saved
# model goes to tests/gui/data/section_geometry/link_saved_out.inp for review.
add_swmmvis_gui_test(test_section_geometry_link
    test_section_geometry_link.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_section_geometry_link)

# Slice BQ Phase 6.7.1 — CurveEditorDialog + CurveProvider + CurveRegistry + CurvePointTableModel
# coverage. Links the app's sources: the dialog hosts the section geometry editor for XPOLYGON
# curves (issue #15 Phase 6a).
add_swmmvis_gui_test(test_curve_editor_dialog
    test_curve_editor_dialog.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_curve_editor_dialog)
target_compile_definitions(test_curve_editor_dialog PRIVATE
    SECTION_BOUNDARY_IO_OUT="${CMAKE_SOURCE_DIR}/tests/output/section_boundary_io")

add_swmmvis_gui_test(test_nodestructurebulk
    test_nodestructurebulk.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_nodestructurebulk)

add_swmmvis_gui_test(test_bulktypeconversion
    test_bulktypeconversion.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_bulktypeconversion)



# Owned groundwater dialogs now share the layer-aware checked exchange writer.
target_sources(test_groundwaterexchangedialog PRIVATE
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
# The app sources arrive after add_swmmvis_gui_test() looked at the source list, so the
# sources that depend on them (ThemeManager's platform accessibility reader) are added here.
_swmmvis_gui_test_app_extras(test_groundwaterexchangedialog ${SWMMVIS_TEST_SOURCES} ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_groundwaterexchangedialog)
target_link_libraries(test_groundwaterexchangedialog PRIVATE swmmvis_build_info)

# The owned coverage/loading dialog now uses the shared layer-aware writer.
target_sources(test_subcatch_coverage_loadings PRIVATE
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
# The app sources arrive after add_swmmvis_gui_test() looked at the source list, so the
# sources that depend on them (ThemeManager's platform accessibility reader) are added here.
_swmmvis_gui_test_app_extras(test_subcatch_coverage_loadings ${SWMMVIS_TEST_SOURCES} ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_subcatch_coverage_loadings)
target_link_libraries(test_subcatch_coverage_loadings PRIVATE swmmvis_build_info)

# Data objects (pollutants / land uses / aquifers / streets / inlets) as
# Attribute Table sources, and the registry's open-for-object dispatch behind
# Object Browser "Edit…" / double-click
# (workplans/DATA_OBJECT_EDIT_AND_ATTRIBUTE_TABLE_PLAN_2026-10-02.md).
add_swmmvis_gui_test(test_dataobjectattributetable
    test_dataobjectattributetable.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_dataobjectattributetable)

# Phase 0 reproduction (recording, not a gate): time series edits made in the
# editor dialog, saved through the real saveAs to .inp and GeoPackage, reopened
# (workplans/DATA_OBJECT_APPLY_REVERT_PLAN_2026-11-11.md section 6).
add_swmmvis_gui_test(test_timeseries_persistence_repro
    test_timeseries_persistence_repro.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_timeseries_persistence_repro)

# Phase 1 gate: an edit held by an open Pollutant / Aquifer / Street / Inlet /
# Transect editor must be in the file written by Save (.inp and GeoPackage).
add_swmmvis_gui_test(test_dataobject_save_roundtrip
    test_dataobject_save_roundtrip.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_dataobject_save_roundtrip)

# Phase 2 gate: explicit Apply / Revert in a data object editor against a real
# model (Pollutant pilot) — draft invisible until Apply, one undo step that
# reaches the engine after the editor closed, conflict, refusal, save.
add_swmmvis_gui_test(test_dataobject_draft_session
    test_dataobject_draft_session.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_dataobject_draft_session)

# Rain-gage file / column / format coupling — review follow-ups R3 (a path edit
# reconciles the column and undoes as one step) and A-2 (the file format is
# explicitly settable, which is the only way back out of USER_CSV).
add_swmmvis_gui_test(test_raingagefilecolumn
    test_raingagefilecolumn.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_raingagefilecolumn)

# Simulation Options no-edit round trip — Apply with no edits must write
# nothing (dirty count false AND the dialog-owned .inp sections unchanged) on
# a DYNWAVE, a 2D and an FV deck. Safety net for the dialog restructure
# (EXECUTION_PLAN_OPTIONS_TRANSPORT_OUTPUT_2026-09-04.md P0/P3).
add_swmmvis_gui_test(test_simulationoptions_roundtrip
    test_simulationoptions_roundtrip.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_simulationoptions_roundtrip)

# Structural contract for the Simulation Options tabbed restructure
# (OPTIONS_DIALOG_TABBED_RESTRUCTURE_PLAN_2026-09-07.md §6). Landed against the
# untabbed layout so the object names, the option-editor reachability set and
# the sidebar order are pinned BEFORE any widget moves between pages; the tab
# gate and no-scroll slots join it as each page is tabbed.
# Review G-09 — Check Model: message parsing, object links, the engine check and the window.
add_swmmvis_gui_test(test_modelcheck
    test_modelcheck.cpp
    ${CMAKE_SOURCE_DIR}/src/simulation/modelcheck.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/modelcheckdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/modelcheckdialog.h
)
target_link_libraries(test_modelcheck PRIVATE Qt6::Concurrent)

# Review G-09 — hot-start inspector: native and SWMM 5 files, units, edits written and read back.
add_swmmvis_gui_test(test_hotstartinspector
    test_hotstartinspector.cpp
    ${CMAKE_SOURCE_DIR}/src/simulation/hotstartdocument.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/hotstartinspectordialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/hotstartinspectordialog.h
)

# Review G-01 — the model's [LABELS], [BACKDROP] and [PROFILES]: text read and written, engine
# sections read and written back under the file's spelling.
add_swmmvis_gui_test(test_modelannotations
    test_modelannotations.cpp
    ${CMAKE_SOURCE_DIR}/src/project/modelannotations.cpp
)

# Review G-01 — the model's labels and backdrop as map layers: one labels layer per model, edits
# written to [LABELS], undo, save, the backdrop placed at its DIMENSIONS, and project reopen
# without duplicates.
add_swmmvis_gui_test(test_modelannotationlayers
    test_modelannotationlayers.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_modelannotationlayers)

add_swmmvis_gui_test(test_simulationoptions_gates
    test_simulationoptions_gates.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_simulationoptions_gates)

# T7 (2026-09-10) — PreferencesDialog had no automated test at all before the
# tabbed restructure folded two of its fifteen sidebar rows into a third.
# Redirects QSettings to tests/gui/data/prefs_roundtrip_artifacts/ in
# initTestCase(), BEFORE anything can call PreferencesManager::instance() (its
# QSettings binds once, in a function-local static, and never reloads).
add_swmmvis_gui_test(test_preferencesdialog_roundtrip
    test_preferencesdialog_roundtrip.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_preferencesdialog_roundtrip)
# Preferences → Extensions → Installed lists the conformance fixture extension.
target_compile_definitions(test_preferencesdialog_roundtrip PRIVATE
    SDK_CONFORMANCE_DIRECTORY="$<TARGET_FILE_DIR:sdk_conformance>")
add_dependencies(test_preferencesdialog_roundtrip sdk_conformance)

# E1 (2026-09-07) — Simulation Options 2D page Output group: OUTPUT_PRECISION
# / OUTPUT_COMPRESSION / REPORT_2D_STEP / REPORT_2D_VARIABLES /
# REPORT_2D_SPECIES seed their defaults, write their engine spellings, and
# re-open + Apply is the identity (seconds vs HH:MM:SS, preset vs token list).
add_swmmvis_gui_test(test_2d_output_options_page
    test_2d_output_options_page.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_2d_output_options_page)

add_swmmvis_gui_test(test_2d_momentum_options
    test_2d_momentum_options.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_2d_momentum_options)


# U1 (2026-09-07) — Processes & Modules hub: the engine-computed transport
# matrix on the Models page mirrors the 2D page's TRANSPORT_* boxes, the 2D
# Processes group seeds/writes the E2 keys, and the [PROCESS_COMPONENTS]
# table stages registrations/removals that land on Apply.
add_swmmvis_gui_test(test_processes_hub
    test_processes_hub.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_processes_hub)

add_swmmvis_gui_test(test_processcomponentsmodel
    test_processcomponentsmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/processcomponentsmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/processcomponentsmodel.h)
target_compile_definitions(test_processcomponentsmodel PRIVATE
    GUI_TEST_DATA_DIR="${GUI_TEST_DATA_DIR}")

# U5 (2026-09-07) — the 2D page Groundwater group: [2D_OPTIONS] GROUNDWATER /
# GW_ET round-trip, the infiltration-destination lock the engine's D-I4
# exclusion implies, and the [GW_*] authored-row summary.
add_swmmvis_gui_test(test_gw_page_keys
    test_gw_page_keys.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_gw_page_keys)

# Rain-gage map position ([SYMBOLS] X/Y) — the Property Browser exposes it and
# the Attribute Table columns are editable, both routed through
# SWMMModelLayer::applyGageMove so the cached scene point tracks the engine.
add_swmmvis_gui_test(test_raingagecoords
    test_raingagecoords.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_raingagecoords)
# Delete/undo round trips (review E-04) write their input and saved .inp files here.
target_compile_definitions(test_raingagecoords PRIVATE
    SWMMVIS_DELETE_UNDO_OUTPUT_DIR="${CMAKE_SOURCE_DIR}/tests/output/delete_undo_2026-11-12")

# Rainfall Visualization dialog — engine-resolved gage series across all three
# source kinds (inline [TIMESERIES], standard .dat rain file, multi-column
# CSV), failed-file surfacing, basis switching, shared per-gage time axis.
add_swmmvis_gui_test(test_rainfallvisualizationdialog
    test_rainfallvisualizationdialog.cpp
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc # real icons: themed-glyph check
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_rainfallvisualizationdialog)

# Toolbar selection ops — SelectionOps::invert (category-scoped Invert
# Selection), SelectionOps::trace (Select Upstream / Downstream with
# subcatchment outlet chaining), and AttributeTablePanel::selectionAsTsv
# (Copy). Constructs a real AttributeTablePanel (a QWidget), so QTEST_MAIN
# under the offscreen QPA — same shape as test_asyncload above.
add_swmmvis_gui_test(test_selectionops
    test_selectionops.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_selectionops)

# Select by Location (2026-12-03): the engine's relations against every target kind, selected-
# only sources (layer-side, not the bus), model and mesh sources, distance, reprojection, cancel,
# the bus modes incl. the new Intersect, and the modeless dialog.
add_swmmvis_gui_test(test_selectbylocation
    test_selectbylocation.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_selectbylocation)
set_property(TEST test_selectbylocation APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_SELECT_BY_LOCATION_TEST_OUTPUT=${CMAKE_SOURCE_DIR}/tests/gui/data/output_selectbylocation")

# LOAD_PERF Phase 3 — batched OGR/PROJ transform equivalence + timing.
# Needs GDAL/OGR for a real OGRCoordinateTransformation, so it links the
# full app deps rather than a lean source list.
add_swmmvis_gui_test(test_batchtransform
    test_batchtransform.cpp
    ${CMAKE_SOURCE_DIR}/src/core/crsreproject.cpp
    ${CMAKE_SOURCE_DIR}/include/core/crsreproject.h
    # reprojectModel() in the same TU reaches SpatialReferenceSystem.
    ${CMAKE_SOURCE_DIR}/src/map/spatialreferencesystem.cpp
    ${CMAKE_SOURCE_DIR}/include/map/spatialreferencesystem.h
)
swmmvis_link_full_app_deps(test_batchtransform)


# Bulk delete — SWMMModelLayer::BulkEdit + BulkEditCommand. Deleting a
# selection must run the derived-cache rebuild ONCE for the whole batch, in
# both directions, and must resync link endpoint indices from the engine
# afterwards or every link past a deleted node draws to the wrong nodes with
# no error. Constructs DeleteObjectCommand directly (nothing else does).
add_swmmvis_gui_test(test_bulkdelete
    test_bulkdelete.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_bulkdelete)
# Delete/undo round trips (review E-04) write their input and saved .inp files here.
target_compile_definitions(test_bulkdelete PRIVATE
    SWMMVIS_DELETE_UNDO_OUTPUT_DIR="${CMAKE_SOURCE_DIR}/tests/output/delete_undo_2026-11-12")

# Link direction flip — swapping node1/node2 is the easy half. Interior
# vertices are stored upstream -> downstream, so a flip that does not reverse
# them draws a zig-zag with no error anywhere; a conduit's offsets and
# entry/exit losses are attached to an end, so leaving them on their slots
# silently moves the invert profile. Also pins that FlipLinkCommand's
# one-call-for-both-directions undo really is self-inverse.
add_swmmvis_gui_test(test_linkflip
    test_linkflip.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_linkflip)

# Conduit split (insert junction on conduit) keeps the render-facing SoA in
# step with m_links across redo / undo / redo, for a straight conduit and one
# with an interior vertex (HANDOFF_SPLIT_LINK_DISAPPEARS_2026-09-10.md). The
# engine-only tests/unit/test_junction_split_layer.cpp cannot see this path.
add_swmmvis_gui_test(test_conduit_split_caches
    test_conduit_split_caches.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_conduit_split_caches)

# The generic add-node tools split a conduit when the click lands on one
# (ADDNODE_SPLIT_REDESIGN_PLAN_2026-09-10.md): junction / storage / divider
# insert by splitting, outfall is refused, empty canvas places freely — driven
# through the real MapCanvas press/release path in a project window.
add_swmmvis_gui_test(test_addnode_split_tool
    test_addnode_split_tool.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_addnode_split_tool)

# Capture-node pick on the map — NodePickSession + pick tool, the non-modal
# InletJunctionSetupDialog, the inlet-junction tool's accepted() insert, and
# the Properties-panel DataObjectPickerEditor writing through the layer.
add_swmmvis_gui_test(test_capture_node_pick
    test_capture_node_pick.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_capture_node_pick)

# 1D↔2D node coupling (fine-scale coupling plan §7.1–7.2): the coupling
# selector's staged bulk edits applied as one undoable step through
# SWMMModelLayer, illegal types refused before any write.
add_swmmvis_gui_test(test_nodecoupling2d_edits
    test_nodecoupling2d_edits.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_nodecoupling2d_edits)
target_compile_definitions(test_nodecoupling2d_edits PRIVATE
    SWMMVIS_NODECOUPLING_OUTPUT_DIR="${CMAKE_SOURCE_DIR}/tests/output/nodecoupling2d_edits")

# Sealed-lid blowout marker: Coupled Nodes style and legend, mesh-layer markers,
# the 2D sidecar and live sources, the runner's per-tick lid states and the
# project window's frame-follow. Runs the manual's coupling structures deck;
# the run, its lid transitions and the rendered markers stay in the output dir.
add_swmmvis_gui_test(test_coupled_node_blowout_marker
    test_coupled_node_blowout_marker.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
swmmvis_link_full_app_deps(test_coupled_node_blowout_marker)
target_compile_definitions(test_coupled_node_blowout_marker PRIVATE
    SWMMVIS_BLOWOUT_OUTPUT_DIR="${CMAKE_SOURCE_DIR}/tests/gui/data/output_blowout_marker"
    SWMMVIS_COUPLING_DECK="${CMAKE_SOURCE_DIR}/docs/manual/tutorials/models/coupling_structures.inp")

# Remap 1D↔2D dialog: per-phase launch/refresh timings (timings.csv) and a
# frozen dry-run baseline that speedups must reproduce. Default model is
# examples/bellinge_2d; SWMMVIS_REMAP_TIMING_INP points it at any other.
add_swmmvis_gui_test(test_remap1d2d_dialog
    test_remap1d2d_dialog.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_remap1d2d_dialog)
target_compile_definitions(test_remap1d2d_dialog PRIVATE
    SWMMVIS_REMAP_REPO_DIR="${CMAKE_SOURCE_DIR}"
    SWMMVIS_REMAP_OUTPUT_DIR="${CMAKE_SOURCE_DIR}/tests/gui/data/output_remap1d2d_timing"
    SWMMVIS_REMAP_BUILD_TYPE="$<CONFIG>")
set_tests_properties(test_remap1d2d_dialog PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QTEST_FUNCTION_TIMEOUT=600000"
    TIMEOUT 900)

# A plain click on a link selects only that link (not its end nodes or a
# same-named node). Click log: tests/output/link_click_selection/.
add_swmmvis_gui_test(test_link_click_selection
    test_link_click_selection.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_link_click_selection)

# Offset mode / link direction round-trip — Open -> Save must keep the
# authored LINK_OFFSETS convention (elevations stay elevations) and the
# authored From/To of adverse-slope conduits, which the engine normalizes at
# open (see workplans/OFFSET_MODE_AND_LINK_DIRECTION_FIX_PLAN_2026-09-02.md).
add_swmmvis_gui_test(test_offsetmode_roundtrip
    test_offsetmode_roundtrip.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_offsetmode_roundtrip)

# Object-creation defaults — drawn objects must land with the configured
# ObjectDefaults for the active unit system; geometry-derived overrides win;
# undo rolls the whole object back (see
# workplans/OBJECT_CREATION_DEFAULTS_PLAN_2026-08-03.md).
add_swmmvis_gui_test(test_object_creation_defaults
    test_object_creation_defaults.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_object_creation_defaults)

# UI redesign P0 — standalone audit of forms/swmmvis.ui. The form declares
# MapCanvas as a customwidget but never instantiates one, so Ui::SWMMVis
# sets up on a bare QMainWindow with no app linkage (Qt-only, fast).
# Guards: no bare-word/media-key shortcuts, no duplicate shortcuts, every
# action has text, repaired-shortcut regression anchors.
# The .ui is deliberately NOT a direct source (see the collision note above
# SWMMVIS_TEST_SOURCES) — AUTOUIC finds it via the absolute search path when
# the .cpp does `#include "ui_swmmvis.h"`.
add_swmmvis_gui_test(test_ui_form_audit
    test_ui_form_audit.cpp
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
set_target_properties(test_ui_form_audit PROPERTIES
    AUTOUIC ON
    AUTOUIC_SEARCH_PATHS "${CMAKE_SOURCE_DIR}/forms")

# UI redesign P1 — action catalog integrity (unique ids/objectNames,
# default shortcuts parse + no duplicates, tab ids known) and
# ActionRegistry behavior (adopt-in-place identity, QSettings override
# persistence, tag enable/disable, conflict lookup, keyClick firing).
# Both link only actionregistry.cpp — no app object graph.
add_swmmvis_gui_test(test_action_catalog
    test_action_catalog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/actionregistry.h
    ${CMAKE_SOURCE_DIR}/src/ui/actionregistry.cpp
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
add_swmmvis_gui_test(test_action_registry
    test_action_registry.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/actionregistry.h
    ${CMAKE_SOURCE_DIR}/src/ui/actionregistry.cpp
)

# UI redesign P2 — ThemeManager behavior (mode switching, palette
# application, themeChanged discipline, offscreen System→Light fallback)
# and the WCAG AA contrast gate over the design tokens (pure math, both
# schemes; fails any token edit that regresses text contrast).
add_swmmvis_gui_test(test_theme_manager
    test_theme_manager.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
add_swmmvis_gui_test(test_theme_contrast
    test_theme_contrast.cpp
)
# Scenario management (HydroCouple/openswmm.gui#20): the history models and the service, read
# from a project the test builds with the engine (scenarios, revisions, a milestone, runs and a
# working copy). The project, the run report and the CSV and Markdown exports stay in
# tests/output/scenario_models for review.
add_swmmvis_gui_test(test_scenario_models
    test_scenario_models.cpp
    scenario_fixture.h
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariohistory.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariohistory.cpp
    ${CMAKE_SOURCE_DIR}/include/history/revisiongraphmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/revisiongraphmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariolistmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariolistmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/changesetmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/changesetmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/patchdigest.h
    ${CMAKE_SOURCE_DIR}/src/history/patchdigest.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenarioservice.h
    ${CMAKE_SOURCE_DIR}/src/history/scenarioservice.cpp
    ${CMAKE_SOURCE_DIR}/include/history/engineobjectdescriber.h
    ${CMAKE_SOURCE_DIR}/src/history/engineobjectdescriber.cpp
)
target_link_libraries(test_scenario_models PRIVATE Qt6::Concurrent)
target_compile_definitions(test_scenario_models PRIVATE
    SCENARIO_TEST_MODEL="${CMAKE_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
    SCENARIO_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/scenario_models")
set_tests_properties(test_scenario_models PROPERTIES TIMEOUT 300)
# Scenario management G4: the edit journal follows the window's undo stack (pushes, undo, redo,
# merges, the undo limit, commits, clears, macros and renames).
add_swmmvis_gui_test(test_journal_recorder
    test_journal_recorder.cpp
    ${CMAKE_SOURCE_DIR}/include/history/journalrecorder.h
    ${CMAKE_SOURCE_DIR}/src/history/journalrecorder.cpp
)
# Scenario management G5: the Commit revision dialog (screen 03): header, journal draft, Commit /
# Commit and run, milestone name, model-check banner, accessibility. Light and dark captures go
# to tests/output/scenario_dialogs for the conformance review.
add_swmmvis_gui_test(test_commit_revision_dialog
    test_commit_revision_dialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/commitrevisiondialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/commitrevisiondialog.cpp
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/history/changesetmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/changesetmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/patchdigest.h
    ${CMAKE_SOURCE_DIR}/src/history/patchdigest.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/theme/iconfactory.cpp
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
target_link_libraries(test_commit_revision_dialog PRIVATE Qt6::Svg)
target_compile_definitions(test_commit_revision_dialog PRIVATE
    SCENARIO_DIALOG_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/scenario_dialogs")
# Scenario management: History › Milestone… names a revision; the name must be new.
add_swmmvis_gui_test(test_milestone_dialog
    test_milestone_dialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/milestonedialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/milestonedialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_compile_definitions(test_milestone_dialog PRIVATE
    SCENARIO_DIALOG_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/scenario_dialogs")
# Scenario management: History › Switch scenario… lists the scenarios and asks about uncommitted
# changes only when the switch replaces them.
add_swmmvis_gui_test(test_switch_scenario_dialog
    test_switch_scenario_dialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/switchscenariodialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/switchscenariodialog.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariohistory.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariohistory.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariolistmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariolistmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/revisiongraphmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/revisiongraphmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_compile_definitions(test_switch_scenario_dialog PRIVATE
    SCENARIO_DIALOG_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/scenario_dialogs")
# Scenario management G9: New scenario from this run… shows the run, starts at its revision or
# at its scenario's latest, and asks about uncommitted changes only when the switch replaces them.
add_swmmvis_gui_test(test_new_scenario_dialog
    test_new_scenario_dialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/newscenariodialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/newscenariodialog.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariohistory.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariohistory.cpp
    ${CMAKE_SOURCE_DIR}/include/history/revisiongraphmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/revisiongraphmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_compile_definitions(test_new_scenario_dialog PRIVATE
    SCENARIO_DIALOG_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/scenario_dialogs")
# Scenario management G10: a patch checked against a scenario in each conflict mode (Strict,
# Interactive with answers, Force; Three-way refused), applied to copies of an engine-built
# project left in tests/output/patch_apply_model for review.
add_swmmvis_gui_test(test_patch_apply_model
    test_patch_apply_model.cpp
    scenario_fixture.h
    patch_fixture.h
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/history/patchapplymodel.h
    ${CMAKE_SOURCE_DIR}/src/history/patchapplymodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariohistory.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariohistory.cpp
    ${CMAKE_SOURCE_DIR}/include/history/changesetmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/changesetmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/patchdigest.h
    ${CMAKE_SOURCE_DIR}/src/history/patchdigest.cpp
    ${CMAKE_SOURCE_DIR}/include/history/engineobjectdescriber.h
    ${CMAKE_SOURCE_DIR}/src/history/engineobjectdescriber.cpp
)
target_compile_definitions(test_patch_apply_model PRIVATE
    SCENARIO_TEST_MODEL="${CMAKE_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
    SCENARIO_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/patch_apply_model")
set_tests_properties(test_patch_apply_model PROPERTIES TIMEOUT 300)
# Scenario provenance phase 4, G17/G18: a patch series checked against a project whose objects
# it matches by location (screen 18): the series model's tabs, answers numbered across the
# series, picks written as an ID map, and the Matched text. Projects, the series and the maps
# are left in tests/output/patch_series_model for review.
add_swmmvis_gui_test(test_patch_series_model
    test_patch_series_model.cpp
    scenario_fixture.h
    patch_fixture.h
    series_fixture.h
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/history/patchseriesmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/patchseriesmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/patchapplymodel.h
    ${CMAKE_SOURCE_DIR}/src/history/patchapplymodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariohistory.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariohistory.cpp
    ${CMAKE_SOURCE_DIR}/include/history/changesetmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/changesetmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/patchdigest.h
    ${CMAKE_SOURCE_DIR}/src/history/patchdigest.cpp
    ${CMAKE_SOURCE_DIR}/include/history/engineobjectdescriber.h
    ${CMAKE_SOURCE_DIR}/src/history/engineobjectdescriber.cpp
)
target_compile_definitions(test_patch_series_model PRIVATE
    SCENARIO_TEST_MODEL="${CMAKE_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
    SCENARIO_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/patch_series_model")
set_tests_properties(test_patch_series_model PROPERTIES TIMEOUT 300)
# Scenario management G10: History › Apply patch… (screen 04) driven on a real check (modes,
# answers, a typed value, the report) and History › Export patch…; light and dark captures go
# to tests/output/scenario_dialogs for the conformance review.
add_swmmvis_gui_test(test_apply_patch_dialog
    test_apply_patch_dialog.cpp
    scenario_fixture.h
    patch_fixture.h
    series_fixture.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/applypatchdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/applypatchdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/exportpatchdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/exportpatchdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/history/exportseriesmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/exportseriesmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/patchseriesmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/patchseriesmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/patchpreviewview.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/patchpreviewview.cpp
    ${CMAKE_SOURCE_DIR}/include/history/patchapplymodel.h
    ${CMAKE_SOURCE_DIR}/src/history/patchapplymodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariohistory.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariohistory.cpp
    ${CMAKE_SOURCE_DIR}/include/history/changesetmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/changesetmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/patchdigest.h
    ${CMAKE_SOURCE_DIR}/src/history/patchdigest.cpp
    ${CMAKE_SOURCE_DIR}/include/history/engineobjectdescriber.h
    ${CMAKE_SOURCE_DIR}/src/history/engineobjectdescriber.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_compile_definitions(test_apply_patch_dialog PRIVATE
    SCENARIO_TEST_MODEL="${CMAKE_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
    SCENARIO_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/apply_patch_dialog"
    SCENARIO_DIALOG_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/scenario_dialogs")
set_tests_properties(test_apply_patch_dialog PROPERTIES TIMEOUT 300)
# Scenario management G14: History › Update from Baseline… (screen 05) on real dry runs (every
# outcome, inclusion, answers across methods), an update and its undo through the engine and the
# service, and the dialog; light and dark captures go to tests/output/scenario_dialogs.
add_swmmvis_gui_test(test_update_scenarios_dialog
    test_update_scenarios_dialog.cpp
    scenario_fixture.h
    patch_fixture.h
    update_fixture.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/updatescenariosdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/updatescenariosdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/history/updateplanmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/updateplanmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariohistory.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariohistory.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenarioservice.h
    ${CMAKE_SOURCE_DIR}/src/history/scenarioservice.cpp
    ${CMAKE_SOURCE_DIR}/include/history/revisiongraphmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/revisiongraphmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariolistmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariolistmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/changesetmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/changesetmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/patchdigest.h
    ${CMAKE_SOURCE_DIR}/src/history/patchdigest.cpp
    ${CMAKE_SOURCE_DIR}/include/history/engineobjectdescriber.h
    ${CMAKE_SOURCE_DIR}/src/history/engineobjectdescriber.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_link_libraries(test_update_scenarios_dialog PRIVATE Qt6::Concurrent)
target_compile_definitions(test_update_scenarios_dialog PRIVATE
    SCENARIO_TEST_MODEL="${CMAKE_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
    SCENARIO_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/update_scenarios_dialog"
    SCENARIO_DIALOG_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/scenario_dialogs")
set_tests_properties(test_update_scenarios_dialog PROPERTIES TIMEOUT 300)
# Scenario provenance phase 4, G22: Scenario Manager › Clean up… — what a dry run says would go by
# part and run rule, the clean up through the service, and the dialog; light and dark captures go
# to tests/output/scenario_dialogs.
add_swmmvis_gui_test(test_clean_up_history_dialog
    test_clean_up_history_dialog.cpp
    scenario_fixture.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/cleanuphistorydialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/cleanuphistorydialog.cpp
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/history/cleanupmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/cleanupmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariohistory.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariohistory.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenarioservice.h
    ${CMAKE_SOURCE_DIR}/src/history/scenarioservice.cpp
    ${CMAKE_SOURCE_DIR}/include/history/revisiongraphmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/revisiongraphmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariolistmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariolistmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/changesetmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/changesetmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/patchdigest.h
    ${CMAKE_SOURCE_DIR}/src/history/patchdigest.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_link_libraries(test_clean_up_history_dialog PRIVATE Qt6::Concurrent)
target_compile_definitions(test_clean_up_history_dialog PRIVATE
    SCENARIO_TEST_MODEL="${CMAKE_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
    SCENARIO_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/clean_up_history_dialog"
    SCENARIO_DIALOG_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/scenario_dialogs")
set_tests_properties(test_clean_up_history_dialog PROPERTIES TIMEOUT 300)
# Scenario Manager › More results to keep…: the optional result groups of a run, their sizes and the
# dialog; captures go to tests/output/scenario_dialogs.
add_swmmvis_gui_test(test_more_run_results
    test_more_run_results.cpp
    ${CMAKE_SOURCE_DIR}/include/simulation/runresultgroups.h
    ${CMAKE_SOURCE_DIR}/src/simulation/runresultgroups.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/morerunresultsdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/morerunresultsdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_compile_definitions(test_more_run_results PRIVATE
    SCENARIO_TEST_MODEL="${CMAKE_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
    SCENARIO_DIALOG_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/scenario_dialogs")
# Scenario provenance phase 4, G27: File › Export project… — the parts, sizes and files left out,
# the export through the service, and the dialog; the exported projects go to
# tests/output/export_project_dialog, light and dark captures to tests/output/scenario_dialogs.
add_swmmvis_gui_test(test_export_project_dialog
    test_export_project_dialog.cpp
    scenario_fixture.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/exportprojectdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/exportprojectdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/history/exportprojectmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/exportprojectmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/cleanupmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/cleanupmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariohistory.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariohistory.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenarioservice.h
    ${CMAKE_SOURCE_DIR}/src/history/scenarioservice.cpp
    ${CMAKE_SOURCE_DIR}/include/history/revisiongraphmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/revisiongraphmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariolistmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariolistmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/changesetmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/changesetmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/patchdigest.h
    ${CMAKE_SOURCE_DIR}/src/history/patchdigest.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_link_libraries(test_export_project_dialog PRIVATE Qt6::Concurrent)
target_compile_definitions(test_export_project_dialog PRIVATE
    SCENARIO_TEST_MODEL="${CMAKE_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
    SCENARIO_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/export_project_dialog"
    SCENARIO_DIALOG_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/scenario_dialogs")
set_tests_properties(test_export_project_dialog PROPERTIES TIMEOUT 300)
# Scenario provenance phase 4, G23: the Control actions tab — what a run's rules and API calls set,
# read from real runs, its filters, counts, CSV and rule changes; the project, the CSV and light and
# dark captures go to tests/output/control_actions.
add_swmmvis_gui_test(test_control_actions
    test_control_actions.cpp
    scenario_fixture.h
    control_actions_fixture.h
    ${CMAKE_SOURCE_DIR}/include/history/controlactionsmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/controlactionsmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/panels/controlactionspanel.h
    ${CMAKE_SOURCE_DIR}/src/ui/panels/controlactionspanel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/overlaychrome.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/overlaychrome.cpp
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariohistory.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariohistory.cpp
    ${CMAKE_SOURCE_DIR}/include/history/revisiongraphmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/revisiongraphmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/changesetmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/changesetmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/patchdigest.h
    ${CMAKE_SOURCE_DIR}/src/history/patchdigest.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_link_libraries(test_control_actions PRIVATE Qt6::Concurrent Qt6::Svg)
target_compile_definitions(test_control_actions PRIVATE
    SCENARIO_TEST_MODEL="${CMAKE_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
    CONTROL_ACTIONS_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/control_actions")
set_tests_properties(test_control_actions PROPERTIES TIMEOUT 300)
# Scenario provenance phase 3, G13: History › Combine into… — the merge the engine makes of the
# fixture's two scenarios, the plan the model makes of it (results, answers), a combine answered
# and committed and one given up through the engine and the service, and the dialog; light and
# dark captures go to tests/output/scenario_dialogs.
add_swmmvis_gui_test(test_combine_into_dialog
    test_combine_into_dialog.cpp
    scenario_fixture.h
    patch_fixture.h
    combine_fixture.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/combineintodialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/combineintodialog.cpp
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/history/combineplanmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/combineplanmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariohistory.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariohistory.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenarioservice.h
    ${CMAKE_SOURCE_DIR}/src/history/scenarioservice.cpp
    ${CMAKE_SOURCE_DIR}/include/history/revisiongraphmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/revisiongraphmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariolistmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariolistmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/changesetmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/changesetmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/patchdigest.h
    ${CMAKE_SOURCE_DIR}/src/history/patchdigest.cpp
    ${CMAKE_SOURCE_DIR}/include/history/engineobjectdescriber.h
    ${CMAKE_SOURCE_DIR}/src/history/engineobjectdescriber.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_link_libraries(test_combine_into_dialog PRIVATE Qt6::Concurrent)
target_compile_definitions(test_combine_into_dialog PRIVATE
    SCENARIO_TEST_MODEL="${CMAKE_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
    SCENARIO_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/combine_into_dialog"
    SCENARIO_DIALOG_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/scenario_dialogs")
set_tests_properties(test_combine_into_dialog PROPERTIES TIMEOUT 300)
# Scenario provenance phase 3, G16: the map view a revision keeps: what it takes of the project
# settings, what restoring it replaces and keeps, and its summary.
add_swmmvis_gui_test(test_saved_view
    test_saved_view.cpp
    ${CMAKE_SOURCE_DIR}/include/history/savedview.h
    ${CMAKE_SOURCE_DIR}/src/history/savedview.cpp
)
# Interface modernization V2 — the token-generated chrome stylesheet: parses, holds only token
# colors, light and dark differ, high contrast widens focus, ThemeManager installs it. Set
# SWMMVIS_CHROME_GALLERY_OUTPUT to write a control gallery per scheme.
add_swmmvis_gui_test(test_chrome_style
    test_chrome_style.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/delegates/datetimedelegate.h
    ${CMAKE_SOURCE_DIR}/src/ui/delegates/datetimedelegate.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/chromestyle.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/chromestyle.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/toolbars/ribbongroup.h
    ${CMAKE_SOURCE_DIR}/src/ui/toolbars/ribbongroup.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/toolbars/ribbonsplitbutton.h
    ${CMAKE_SOURCE_DIR}/src/ui/toolbars/ribbonsplitbutton.cpp
)
# The dock title button and dock tab check writes its grabs and measurements here for review;
# the check box and radio indicator check writes its renders under the second folder.
target_compile_definitions(test_chrome_style PRIVATE
    DOCK_CHROME_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/dock_chrome_2026-12-06"
    INDICATOR_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/chrome_indicators_2026-12-08")

# Tooltips — every tooltip wraps at a readable width, with a bold title, paragraphs and lists,
# whatever shows it (widget, item view, header, direct call). Writes sample pictures for review.
add_swmmvis_gui_test(test_tooltip_formatter
    test_tooltip_formatter.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/tooltipformatter.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/tooltipformatter.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_compile_definitions(test_tooltip_formatter PRIVATE
    TOOLTIP_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/tooltips_2027-01-01")

# Welcome-screen chrome — MDI backdrop tracks the theme and TabbedView
# sub-windows stay maximized on activation. Self-contained: the chrome
# helper depends only on QtWidgets + ThemeManager, so no app linkage.
add_swmmvis_gui_test(test_mdi_tab_maximize
    test_mdi_tab_maximize.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/mdiworkspacechrome.h
    ${CMAKE_SOURCE_DIR}/src/ui/mdiworkspacechrome.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)

# Tab tooltips carry the model's full path, because the tab label is only the
# base name. Pins the two QMdiArea facts that makes rest on: no tab tooltip of
# its own, and tab index == subWindowList() position.
add_swmmvis_gui_test(test_mdi_tab_tooltips
    test_mdi_tab_tooltips.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/mdiworkspacechrome.h
    ${CMAKE_SOURCE_DIR}/src/ui/mdiworkspacechrome.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)

# A model's tab has no close button; File > Close (the platform Close key) and the tab's right-click
# menu close it, while the Welcome tab and extension documents keep their close buttons.
add_swmmvis_gui_test(test_model_tab_close
    test_model_tab_close.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
target_compile_definitions(test_model_tab_close PRIVATE
    MODEL_TAB_CLOSE_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/model_tab_close_2026-12"
    MODEL_TAB_CLOSE_FIXTURE_PATH="${PROJECT_SOURCE_DIR}/tests/extensions/data/model.inp")
swmmvis_link_full_app_deps(test_model_tab_close)

# UI redesign P3 — IconFactory / ThemedIconEngine: catalog aliases render,
# light/dark/disabled renders differ, pixmap cache stable, unknown alias
# null. Links the real qrc + theme sources; QSvgRenderer needs Qt6::Svg.
add_swmmvis_gui_test(test_icon_factory
    test_icon_factory.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/theme/iconfactory.cpp
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
    ${CMAKE_CURRENT_SOURCE_DIR}/data/icon_factory/icon_factory_test.qrc
)
target_link_libraries(test_icon_factory PRIVATE Qt6::Svg)

# Interface modernization V6 — the Welcome tab's page (design spec section 5): a view fed through
# setters that reports every request through a signal, by mouse and keyboard, and paints its cards
# with the scheme's tokens. Its recent-file fixture is kept under tests/output for review.
add_swmmvis_gui_test(test_welcomepage
    test_welcomepage.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/welcomepage.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/welcomepage.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/theme/iconfactory.cpp
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
target_link_libraries(test_welcomepage PRIVATE Qt6::Svg)
target_compile_definitions(test_welcomepage PRIVATE
    WELCOMEPAGE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/ui_modernization_2026-12-05/test_welcomepage")

# UI redesign P4 — chrome-color lint: fails on new hex/named-color
# stylesheets or QColor-literal palette writes in chrome code paths
# (src/ui, src/plot, main-window TUs) outside the reviewed allowlist.
add_test(NAME lint_chrome_colors
    COMMAND bash ${CMAKE_SOURCE_DIR}/scripts/lint_chrome_colors.sh)
set_tests_properties(lint_chrome_colors PROPERTIES LABELS "gui")

# UI redesign P6 — CompactToolbarController: tab switching swaps row
# visibility, contextual tab reveal/fallback, last-tab persistence, and
# catalog tab-id vocabulary. Standalone QMainWindow, no app linkage.
add_swmmvis_gui_test(test_compact_toolbar
    test_compact_toolbar.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/toolbars/compacttoolbarcontroller.h
    ${CMAKE_SOURCE_DIR}/src/ui/toolbars/compacttoolbarcontroller.cpp
)

# UI redesign P7 — command palette: fuzzy ranking, model filtering over
# the registry, keyClicks type-filter-Enter end-to-end, Esc dismissal,
# disabled-action refusal.
add_swmmvis_gui_test(test_command_palette
    test_command_palette.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/actionregistry.h
    ${CMAKE_SOURCE_DIR}/src/ui/actionregistry.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/commandpalette.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/commandpalette.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/commandpalettemodel.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/commandpalettemodel.cpp
)

# UI redesign P8 — shortcut editor: assign persists + applies live,
# duplicate binding hard-blocked naming the holder, reserved-key warning,
# reset one/all restores catalog defaults.
add_swmmvis_gui_test(test_shortcut_editor
    test_shortcut_editor.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/actionregistry.h
    ${CMAKE_SOURCE_DIR}/src/ui/actionregistry.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/shortcuteditorwidget.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/shortcuteditorwidget.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)

# UI redesign iteration 2 (D1) — dialog layout persistence: extended
# helper vocabulary (geometry/splitter/header/tab/page/toggle, opt-in by
# objectName, bounds-checked, qt_* ignored) + the app-wide
# DialogLayoutWatcher (restore on first Show, save on Hide/Close,
# noLayoutPersistence opt-out). QSettings isolated to a QTemporaryDir.
add_swmmvis_gui_test(test_dialog_layout_persistence
    test_dialog_layout_persistence.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/dialoglayoutpersistence.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/dialoglayoutwatcher.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/dialoglayoutwatcher.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/plotvariablepickerdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/plotvariablepickerdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/reportseries.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/plotattribute.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/resultdescriptor.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/speciesattributes.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/meshresolutionwidget.cpp
)
target_compile_definitions(test_dialog_layout_persistence PRIVATE
    DIALOG_LAYOUT_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/dialog-labels-2026-10-29")

# Profile attribute tracks — the synced attribute-chart pane below the
# profile plot: options round-trip / signal discipline, the pixel↔virtual-x
# alignment contract, and sampler attribute classification (inline header
# fns — the sampler .cpp itself needs the engine + results layer and is
# exercised in-app per PROFILE_ATTRIBUTE_TRACKS_VERIFICATION.md).
add_swmmvis_gui_test(test_profile_attribute_tracks
    test_profile_attribute_tracks.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileattributetrackoptions.h
    ${CMAKE_SOURCE_DIR}/src/plot/profileattributetrackoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileattributetrackswidget.h
    ${CMAKE_SOURCE_DIR}/src/plot/profileattributetrackswidget.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/plotattribute.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)

# Dialog window management — the MRU register of open modeless dialogs that
# backs the Window menu's recovery entries and the pure-Qt stacking mode.
# Bookkeeping only (offscreen QPA); real multi-monitor z-order behavior is
# covered by the manual checklist in
# workplans/DIALOG_WINDOW_MANAGEMENT_VERIFICATION.md.
add_swmmvis_gui_test(test_dialog_registry
    test_dialog_registry.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/dialogregistry.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/dialogregistry.cpp
)

# UI redesign iteration 2 (D4) — dialog accessibility audit over the
# cheaply-constructible dialogs, guarding the sweep invariants (mnemonic
# uniqueness, icon-only button naming, persistence naming) via the shared
# dialog_a11y_checks.h assertions.
add_swmmvis_gui_test(test_dialog_a11y_standalone
    test_dialog_a11y_standalone.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/colorbutton.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/colorbutton.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/aboutdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/aboutdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/pluginsdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/pluginsdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/registryconsentdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/registryconsentdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/registryinstalldialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/registryinstalldialog.cpp
    ${CMAKE_SOURCE_DIR}/include/plugins/filefilterregistry.h
    ${CMAKE_SOURCE_DIR}/src/plugins/filefilterregistry.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/licenseagreementdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/licenseagreementdialog.cpp
)

# Tools → Plugins with the catalogue: the first-use question, when a request is made, the
# Installed and Browse tabs, and listing text shown as text. Lean: the two dialogs and the
# file-filter registry, over a stand-in network manager that counts requests. No network.
add_swmmvis_gui_test(test_pluginsdialog_registry
    test_pluginsdialog_registry.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/pluginsdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/pluginsdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/registryconsentdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/registryconsentdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/registryinstalldialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/registryinstalldialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/dialoglayoutwatcher.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/dialoglayoutwatcher.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/dialoglayoutpersistence.cpp
    ${CMAKE_SOURCE_DIR}/include/plugins/filefilterregistry.h
    ${CMAKE_SOURCE_DIR}/src/plugins/filefilterregistry.cpp
)
target_include_directories(test_pluginsdialog_registry PRIVATE
    ${CMAKE_SOURCE_DIR}/tests/extensions)
# OpenSSL signs the fixture for the signature case, with a published test key. zlib packs
# the archive the install case downloads from the stand-in network.
target_link_libraries(test_pluginsdialog_registry PRIVATE OpenSSL::Crypto ZLIB::ZLIB)
target_compile_definitions(test_pluginsdialog_registry PRIVATE
    REGISTRY_FIXTURE="${CMAKE_SOURCE_DIR}/tests/extensions/data/registry/index.json"
    REGISTRY_OUTPUT_DIRECTORY="${CMAKE_SOURCE_DIR}/tests/output/registry/window")

# UI redesign iteration 2 (R2) — ribbon framework: pure solver demotion
# order + hysteresis dead band, captioned-group defaultAction mirroring
# and mode switching at constant height, measured width shrinkage,
# widget-host rigidity, and split-button last-used restore + promotion
# on trigger and on programmatic toggled(true). Standalone, no app
# linkage (ribbonlayoutsolver.h is header-only).
add_swmmvis_gui_test(test_ribbongroup
    test_ribbongroup.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/toolbars/ribbongroup.h
    ${CMAKE_SOURCE_DIR}/src/ui/toolbars/ribbongroup.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/toolbars/ribbonsplitbutton.h
    ${CMAKE_SOURCE_DIR}/src/ui/toolbars/ribbonsplitbutton.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/toolbars/ribboncompactor.h
    ${CMAKE_SOURCE_DIR}/src/ui/toolbars/ribboncompactor.cpp
)

# 2D results export (workplans/MESH2D_RESULTS_EXPORT_PLAN_2026-09-09.md) —
# the widget-free exporter: the new rank-1 envelope read, the Shapefile /
# GeoPackage writers, the GeoTIFF writer with per-step bands and a separate
# _max file, the three interpolators, the dry mask and cancel cleanup.
# Deliberately lean: the test supplies its own IMesh2DSource implementations
# (one over Mesh2DH5Reader, one synthetic) so it links the reader and the
# exporter rather than the whole layer / render stack.
add_swmmvis_gui_test(test_mesh2dresultsexport
    test_mesh2dresultsexport.cpp
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dresultsexport.cpp
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dh5reader.cpp
    ${CMAKE_SOURCE_DIR}/src/io/gdaldrivers.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/meshspatialgrid.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/naturalnbinterpolator.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcdt.cpp
    ${CMAKE_SOURCE_DIR}/include/io/mesh2dresultsexport.h
)
target_include_directories(test_mesh2dresultsexport PRIVATE
    ${HDF5_INCLUDE_DIRS} ${GDAL_INCLUDE_DIRS})
target_link_libraries(test_mesh2dresultsexport PRIVATE
    ${HDF5_C_LIBRARIES} GDAL::GDAL predicates_lib nanoflann::nanoflann)

# The "Export 2D Results…" option collector (same plan). Lean: the dialog is
# widget-only, so this links the dialog and the GDAL driver probe it uses to
# hide formats the build cannot write — not the results layer.
add_swmmvis_gui_test(test_mesh2dresultsexportdialog
    test_mesh2dresultsexportdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/mesh2dresultsexportdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/io/gdaldrivers.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/mesh2dresultsexportdialog.h
)
target_include_directories(test_mesh2dresultsexportdialog PRIVATE ${GDAL_INCLUDE_DIRS})
target_link_libraries(test_mesh2dresultsexportdialog PRIVATE GDAL::GDAL)

# Shared painted style controls: real accessibility interfaces, keyboard color
# picking, dialog/panel names and live theme rendering (phase 05).
add_swmmvis_gui_test(test_stylecontrols
    test_stylecontrols.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_stylecontrols)

# Pending mesh-import snapshots: disk ownership and transactional publication,
# independent of widgets, mesh generation and the engine runtime.
add_executable(test_meshimportartifacts test_meshimportartifacts.cpp)
set_target_properties(test_meshimportartifacts PROPERTIES AUTOMOC ON)
target_include_directories(test_meshimportartifacts PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(test_meshimportartifacts PRIVATE Qt6::Core Qt6::Test)
target_compile_definitions(test_meshimportartifacts PRIVATE
    MESH_IMPORT_ARTIFACT_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data/mesh_import_artifacts_out")
add_test(NAME test_meshimportartifacts COMMAND test_meshimportartifacts)
set_tests_properties(test_meshimportartifacts PROPERTIES LABELS "gui")


# Phase25: corridor placement and structured patch authoring.
add_swmmvis_gui_test(test_meshpatchplacement
    test_meshpatchplacement.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshgenerator.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshcdt.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/breaklinestrips.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/pslgprep.cpp
    ${meshkit_SOURCE_DIR}/src/core/editgeometry.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshpatch.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadregion.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadmatch.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadcleanup.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp
    ${meshkit_SOURCE_DIR}/include/mesh/meshpatch.h
)
target_link_libraries(test_meshpatchplacement PRIVATE Qt6::Concurrent predicates_lib)

# Selected GIS centerlines to independent rectangular corridor patches.
add_swmmvis_gui_test(test_corridorsource
    test_corridorsource.cpp
    ${CMAKE_SOURCE_DIR}/src/mesh/corridorsource.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshpatch.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadregion.cpp
)
target_link_libraries(test_corridorsource PRIVATE GDAL::GDAL)

add_swmmvis_gui_test(test_meshcorridorrecipe test_meshcorridorrecipe.cpp)
add_swmmvis_gui_test(test_corridorsourceswidget
    test_corridorsourceswidget.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_corridorsourceswidget)

# Phase34 — preview-session rollback and one undo transaction across Apply.
add_swmmvis_gui_test(test_layerstyledialog_transactions
    test_layerstyledialog_transactions.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_layerstyledialog_transactions)

add_swmmvis_gui_test(test_resultvariables
    test_resultvariables.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_resultvariables)

add_swmmvis_gui_test(test_livegroundwatervariables
    test_livegroundwatervariables.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_livegroundwatervariables)

add_swmmvis_gui_test(test_resultscalargeometry
    test_resultscalargeometry.cpp
    ${CMAKE_SOURCE_DIR}/src/render/resultscalargeometry.cpp)
add_swmmvis_gui_test(test_resultvariableexportdialog
    test_resultvariableexportdialog.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_resultvariableexportdialog)

add_swmmvis_gui_test(test_mesh2dvariablegisexport
    test_mesh2dvariablegisexport.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_mesh2dvariablegisexport)

add_swmmvis_gui_test(test_resultscalarsublayer
    test_resultscalarsublayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/sublayers/resultscalarsublayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/sublayers/isolinesublayer.cpp
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/isolinesublayer.h
    ${CMAKE_SOURCE_DIR}/src/render/sublayers/scalarfillsublayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/classificationscheme.cpp
    ${CMAKE_SOURCE_DIR}/src/render/intervalbinner.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbollayer.cpp
    ${CMAKE_SOURCE_DIR}/src/render/symbolstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/render/legendsymbolitem.cpp
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/resultscalarsublayer.h
    ${CMAKE_SOURCE_DIR}/include/render/sublayers/scalarfillsublayer.h
    ${CMAKE_SOURCE_DIR}/include/render/sublayerstyle.h
    ${CMAKE_SOURCE_DIR}/include/render/isublayer.h
)

add_swmmvis_gui_test(test_mesh2dvariableexport
    test_mesh2dvariableexport.cpp
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dvariableexport.cpp
)
target_link_libraries(test_mesh2dvariableexport PRIVATE GDAL::GDAL Qt6::Quick)

# ── Feature-layer roles, attribute tables and export ─────────────────────────
# workplans/FEATURE_LAYER_ROLES_AND_FIELDS_PLAN_2026-09-30.md R3–R10. Outputs
# land in tests/output/feature_layer_roles_2026-09-30/ (reviewable — CLAUDE.md
# §4.1).

# R3 — the one cell editor for feature columns, against a plain item model.
# Leaf: the delegate, the role registry and the BC-type tokens it lists.
add_swmmvis_gui_test(test_featurefielddelegate
    test_featurefielddelegate.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/panels/featurefielddelegate.cpp
    ${CMAKE_SOURCE_DIR}/src/feature/featureroles.cpp
    ${CMAKE_SOURCE_DIR}/src/feature/featuretypes.cpp
    ${CMAKE_SOURCE_DIR}/src/feature/featuregeometry.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshquadregion.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshbctype.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/panels/featurefielddelegate.h
    ${meshkit_SOURCE_DIR}/include/mesh/meshbctype.h
)
target_link_libraries(test_featurefielddelegate PRIVATE GDAL::GDAL)

# R4 — the role-first New Feature Layer dialog and the custom-field editor;
# a custom Choice field is carried into a GeoPackage and read back.
add_swmmvis_gui_test(test_newfeaturelayerdialog
    test_newfeaturelayerdialog.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_newfeaturelayerdialog)
target_compile_definitions(test_newfeaturelayerdialog PRIVATE
    FEATURE_ROLES_OUT_DIR="${CMAKE_SOURCE_DIR}/tests/output/feature_layer_roles_2026-09-30")

# R7 — what "Open Attribute Table" and "Export…" act on for every kind of
# layer-tree row. Headless: the predicates take layer-type ordinals.
add_swmmvis_gui_test(test_layertree_attributetable
    test_layertree_attributetable.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/panels/layertreetargets.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/panels/layertreecategories.cpp
)

# R3/R5/R6/R7 inside the real panels: delegate edits push one undo command in
# the Attribute Table and the Features dock; "Update fields to role…" on an old
# Region layer; the mesh dialog's pickers filter by geometry and show the role;
# the Attribute Table switches to an object type and a mesh table.
add_swmmvis_gui_test(test_featurelayer_editors
    test_featurelayer_editors.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_featurelayer_editors)
target_compile_definitions(test_featurelayer_editors PRIVATE
    FEATURE_EDITORS_OUT_DIR="${CMAKE_SOURCE_DIR}/tests/output/feature_layer_roles_2026-09-30/editors")

# R8 — the export dialog (format, destination, CRS, options). Full link: the
# CRS picker it opens is part of the app.
add_swmmvis_gui_test(test_exportlayerdialog
    test_exportlayerdialog.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_exportlayerdialog)

# R9 — SWMM objects from engine-loaded models: 11 layers with the right counts,
# vertices and polygons intact, and the Import Feature Layer round trip.
add_swmmvis_gui_test(test_swmmexport
    test_swmmexport.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_swmmexport)
target_compile_definitions(test_swmmexport PRIVATE
    SWMMEXPORT_OUT_DIR="${CMAKE_SOURCE_DIR}/tests/output/feature_layer_roles_2026-09-30/swmmexport")

# Import Feature Layer timings and end-to-end checks
# (workplans/IMPORT_FEATURE_LAYER_SPEED_AND_DEFAULTS_PLAN_2026-12-07.md). Writes a synthetic
# GeoPackage and appends per-stage timings to the output folder; IMPORT_PERF_N sets the size.
add_swmmvis_gui_test(test_importfeaturelayer
    test_importfeaturelayer.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_importfeaturelayer)
target_compile_definitions(test_importfeaturelayer PRIVATE
    IMPORT_FEATURE_LAYER_OUT_DIR="${CMAKE_SOURCE_DIR}/tests/output/import_feature_layer_2026-12-07")
set_tests_properties(test_importfeaturelayer PROPERTIES
    TIMEOUT 3600
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SWMMVIS_GUI_TEST_DATA=${GUI_TEST_DATA_DIR};QTEST_FUNCTION_TIMEOUT=3600000")

# Phase 35 combined surface/groundwater sections and atomic assignment.
add_swmmvis_gui_test(test_profilesectionseries
    test_profilesectionseries.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/profilesectionseries.cpp
    ${CMAKE_SOURCE_DIR}/src/io/profilesectionio.cpp)
add_swmmvis_gui_test(test_profilesectionstore
    test_profilesectionstore.cpp
    ${CMAKE_SOURCE_DIR}/include/project/profilesectionstore.h
    ${CMAKE_SOURCE_DIR}/src/project/profilesectionstore.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/profilesectionseries.cpp
    ${CMAKE_SOURCE_DIR}/src/io/profilesectionio.cpp)
# Saved profiles: options JSON of the 1D profile, attribute tracks and groundwater style.
add_swmmvis_gui_test(test_profileoptions_json
    test_profileoptions_json.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/propertyjson.h
    ${CMAKE_SOURCE_DIR}/src/plot/profileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileplotoptions.h
    ${CMAKE_SOURCE_DIR}/src/plot/profileattributetrackoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileattributetrackoptions.h
    ${CMAKE_SOURCE_DIR}/src/plot/plotattribute.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/groundwatersectionstyle.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/groundwatersectionstyle.h
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileplotoptions.h
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h)
# Saved profiles: an open profile tied to its saved entry (Save, Revert, live updates).
add_swmmvis_gui_test(test_savedprofilebinding
    test_savedprofilebinding.cpp
    ${CMAKE_SOURCE_DIR}/include/project/savedprofilebinding.h
    ${CMAKE_SOURCE_DIR}/src/project/savedprofilebinding.cpp
    ${CMAKE_SOURCE_DIR}/include/project/profilesectionstore.h
    ${CMAKE_SOURCE_DIR}/src/project/profilesectionstore.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/profilesectionseries.cpp
    ${CMAKE_SOURCE_DIR}/src/io/profilesectionio.cpp)
# Saved profiles: the manager's model (rows, filters, rename, duplicate, delete).
add_swmmvis_gui_test(test_savedprofilesmodel
    test_savedprofilesmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/project/savedprofilesmodel.h
    ${CMAKE_SOURCE_DIR}/src/project/savedprofilesmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/project/savedprofiles.h
    ${CMAKE_SOURCE_DIR}/src/project/savedprofiles.cpp
    ${CMAKE_SOURCE_DIR}/include/project/profilesectionstore.h
    ${CMAKE_SOURCE_DIR}/src/project/profilesectionstore.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/profilesectionseries.cpp
    ${CMAKE_SOURCE_DIR}/src/io/profilesectionio.cpp)
# P3: the profile Display panel's rows, a second view on the 2D section's options.
add_swmmvis_gui_test(test_profileelementmodel
    test_profileelementmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileelementmodel.h
    ${CMAKE_SOURCE_DIR}/src/plot/profileelementmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profiledisplayrows.h
    ${CMAKE_SOURCE_DIR}/src/plot/profiledisplayrows.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/profileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileplotoptions.h
    ${CMAKE_SOURCE_DIR}/src/plot/profileattributetrackoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileattributetrackoptions.h
    ${CMAKE_SOURCE_DIR}/src/plot/plotattribute.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileplotoptions.h
    ${CMAKE_SOURCE_DIR}/src/plot/groundwatersectionstyle.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/groundwatersectionstyle.h
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h)
# P3: the profile Display panel (rows opened in place, find, looks, Reset).
add_swmmvis_gui_test(test_profiledisplaypanel
    test_profiledisplaypanel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/profiledisplaypanel.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/profiledisplaypanel.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileelementmodel.h
    ${CMAKE_SOURCE_DIR}/src/plot/profileelementmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profiledisplayrows.h
    ${CMAKE_SOURCE_DIR}/src/plot/profiledisplayrows.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/profileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileplotoptions.h
    ${CMAKE_SOURCE_DIR}/src/plot/profileattributetrackoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileattributetrackoptions.h
    ${CMAKE_SOURCE_DIR}/src/plot/plotattribute.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileplotoptions.h
    ${CMAKE_SOURCE_DIR}/src/plot/groundwatersectionstyle.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/groundwatersectionstyle.h
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h)
# Saved profiles: the manager window.
add_swmmvis_gui_test(test_savedprofilesdialog
    test_savedprofilesdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/savedprofilesdialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/savedprofilesdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/project/savedprofilesmodel.h
    ${CMAKE_SOURCE_DIR}/src/project/savedprofilesmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/project/savedprofiles.h
    ${CMAKE_SOURCE_DIR}/src/project/savedprofiles.cpp
    ${CMAKE_SOURCE_DIR}/include/project/profilesectionstore.h
    ${CMAKE_SOURCE_DIR}/src/project/profilesectionstore.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/profilesectionseries.cpp
    ${CMAKE_SOURCE_DIR}/src/io/profilesectionio.cpp)
# Saved profiles: one list of the project's profiles and the model's [PROFILES].
add_swmmvis_gui_test(test_savedprofiles
    test_savedprofiles.cpp
    ${CMAKE_SOURCE_DIR}/include/project/savedprofiles.h
    ${CMAKE_SOURCE_DIR}/src/project/savedprofiles.cpp)
add_swmmvis_gui_test(test_groundwaterassignment
    ../unit/test_groundwaterassignment.cpp
    ${CMAKE_SOURCE_DIR}/src/assignment/groundwaterassignment.cpp)
add_swmmvis_gui_test(test_rasterfluxintegration
    ../unit/test_rasterfluxintegration.cpp
    ${CMAKE_SOURCE_DIR}/src/assignment/rasterfluxintegration.cpp)
target_link_libraries(test_rasterfluxintegration PRIVATE GDAL::GDAL)
set_property(TEST test_rasterfluxintegration APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_RASTER_FLUX_OUTPUT=${CMAKE_SOURCE_DIR}/workplans/artifacts/phase_36_followthrough/raster_flux")

add_swmmvis_gui_test(test_groundwaterassignmentsampling
    ../unit/test_groundwaterassignmentsampling.cpp
    ${CMAKE_SOURCE_DIR}/src/assignment/meshassignmentsampling.cpp
    ${CMAKE_SOURCE_DIR}/src/mesh/dtmsampler.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/naturalnbinterpolator.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp)
target_link_libraries(test_groundwaterassignmentsampling PRIVATE meshkit::core_qt)
target_link_libraries(test_groundwaterassignmentsampling PRIVATE GDAL::GDAL predicates_lib)

add_swmmvis_gui_test(test_meshprofile_combined
    test_meshprofile_combined.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofileplotwidget.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileplotwidget.h
    ${CMAKE_SOURCE_DIR}/src/plot/groundwatersectionpainter.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/groundwatersectionpainter.h
    ${CMAKE_SOURCE_DIR}/src/plot/groundwatersectionstyle.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/groundwatersectionstyle.h
    ${CMAKE_SOURCE_DIR}/include/results/sigmacolumnmodel.h
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileplotoptions.h
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileinterp.h
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofilesampler.h
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofiletrackswidget.h
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofiletrackswidget.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileserieseditor.h
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofileserieseditor.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/profilesectionseries.cpp
    ${CMAKE_SOURCE_DIR}/src/io/profilesectionio.cpp
)

# 2026-12-21 profile mock: the profiles' water table, saturation shading and color bar, the 1D
# surcharge band and chevrons, the scalar tracks' Remove; renders in
# tests/output/profile_groundwater_2026-12-21.
add_swmmvis_gui_test(test_profile_groundwater_render
    test_profile_groundwater_render.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/profileplotwidget.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileplotwidget.h
    ${CMAKE_SOURCE_DIR}/src/plot/profilebuilder.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profilebuilder.h
    ${CMAKE_SOURCE_DIR}/src/plot/profileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileplotoptions.h
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofileplotwidget.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileplotwidget.h
    ${CMAKE_SOURCE_DIR}/src/plot/groundwatersectionpainter.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/groundwatersectionpainter.h
    ${CMAKE_SOURCE_DIR}/src/plot/groundwatersectionstyle.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/groundwatersectionstyle.h
    ${CMAKE_SOURCE_DIR}/include/results/sigmacolumnmodel.h
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileplotoptions.h
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileinterp.h
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofilesampler.h
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofiletrackswidget.h
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofiletrackswidget.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/profilesectionseries.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/scalarpickerpopup.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/scalarpickerpopup.h
)
target_compile_definitions(test_profile_groundwater_render PRIVATE
    SWMMVIS_PROFILE_GW_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/profile_groundwater_2026-12-21")
target_link_libraries(test_profile_groundwater_render PRIVATE GDAL::GDAL)
# P4: the 1D profile names the element under the pointer (Display panel rows).
add_swmmvis_gui_test(test_profileplot_elementat
    test_profileplot_elementat.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/profileplotwidget.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileplotwidget.h
    ${CMAKE_SOURCE_DIR}/src/plot/profilebuilder.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profilebuilder.h
    ${CMAKE_SOURCE_DIR}/src/plot/profileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/profileplotoptions.h
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofileplotwidget.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileplotwidget.h
    ${CMAKE_SOURCE_DIR}/src/plot/groundwatersectionpainter.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/groundwatersectionpainter.h
    ${CMAKE_SOURCE_DIR}/src/plot/groundwatersectionstyle.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/groundwatersectionstyle.h
    ${CMAKE_SOURCE_DIR}/include/results/sigmacolumnmodel.h
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofileplotoptions.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileplotoptions.h
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofileinterp.h
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofilesampler.h
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/src/plot/numberformat.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/numberformat.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/include/plot/meshprofiletrackswidget.h
    ${CMAKE_SOURCE_DIR}/src/plot/meshprofiletrackswidget.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/profilesectionseries.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/scalarpickerpopup.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/scalarpickerpopup.h
)
target_link_libraries(test_profileplot_elementat PRIVATE GDAL::GDAL)

add_swmmvis_gui_test(test_groundwaterrecipestore
    test_groundwaterrecipestore.cpp
    ${CMAKE_SOURCE_DIR}/include/project/groundwaterrecipestore.h
    ${CMAKE_SOURCE_DIR}/src/project/groundwaterrecipestore.cpp)
add_swmmvis_gui_test(test_surfaceownershipdialog
    test_surfaceownershipdialog.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_surfaceownershipdialog)
set_property(TEST test_surfaceownershipdialog APPEND PROPERTY ENVIRONMENT "SWMMVIS_R4_OUT=${CMAKE_SOURCE_DIR}/tests/verification/surface_r4_2026-10-05/qt")

add_swmmvis_gui_test(test_groundwaterassigndialog
    test_groundwaterassigndialog.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_groundwaterassigndialog)

add_swmmvis_gui_test(test_phase35_projectpersistence
    test_phase35_projectpersistence.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_phase35_projectpersistence)
target_compile_definitions(test_phase35_projectpersistence PRIVATE
    PHASE35_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/workplans/artifacts/phase_35_profiles_forcing/project")

# Valid connected large meshes; default is a small regression. Larger runs are opt-in.
add_swmmvis_gui_test(test_groundwater_large_model
    test_groundwater_large_model.cpp
    ${CMAKE_SOURCE_DIR}/src/assignment/groundwatertransportassignment.cpp
    ${CMAKE_SOURCE_DIR}/src/assignment/groundwaterassignment.cpp)
set_property(TEST test_groundwater_large_model APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_LARGE_GW_OUTPUT=${CMAKE_SOURCE_DIR}/workplans/artifacts/phase_36_followthrough/large_model")

add_swmmvis_gui_test(test_groundwatertransportassignment
    test_groundwatertransportassignment.cpp
    ${CMAKE_SOURCE_DIR}/src/assignment/groundwatertransportassignment.cpp
    ${CMAKE_SOURCE_DIR}/src/assignment/groundwaterassignment.cpp)
target_compile_definitions(test_groundwatertransportassignment PRIVATE
    SWMMVIS_GW_TRANSPORT_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/workplans/artifacts/phase_35_profiles_forcing/transport")

set_property(TEST test_groundwaterassigndialog APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_FORCING_TEST_OUTPUT=${CMAKE_SOURCE_DIR}/workplans/artifacts/phase_35_profiles_forcing/ui_tests")
set_property(TEST test_groundwatertransportassignment APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_GW_TRANSPORT_TEST_OUTPUT=${CMAKE_SOURCE_DIR}/workplans/artifacts/phase_35_profiles_forcing/transport")

# The result-source interface exposes its coordinate transform type.
foreach(profile_target test_profilesectionseries test_profilesectionstore test_meshprofile_combined
                       test_savedprofilebinding test_savedprofilesmodel test_savedprofilesdialog
                       test_profileelementmodel test_profiledisplaypanel)
    target_link_libraries(${profile_target} PRIVATE GDAL::GDAL)
endforeach()

foreach(journey sectionjourney forcingjourney)
    add_swmmvis_gui_test(test_phase35_${journey}
        test_phase35_${journey}.cpp
        ${SWMMVIS_TEST_SOURCES}
        ${SWMMVIS_TEST_EXTRA_SOURCES})
    swmmvis_link_full_app_deps(test_phase35_${journey})
endforeach()
set_property(TEST test_phase35_sectionjourney APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_SECTION_JOURNEY_OUTPUT=${CMAKE_SOURCE_DIR}/workplans/artifacts/phase_35_profiles_forcing/review/section-journey")
set_property(TEST test_phase35_forcingjourney APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_FORCING_JOURNEY_OUTPUT=${CMAKE_SOURCE_DIR}/workplans/artifacts/phase_35_profiles_forcing/forcing_journey")

add_swmmvis_gui_test(test_traceanalysisjourney
    test_traceanalysisjourney.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_traceanalysisjourney)
target_compile_definitions(test_traceanalysisjourney PRIVATE
    TRACE_JOURNEY_OUTPUT="${CMAKE_SOURCE_DIR}/workplans/artifacts/flow_trace_2026-10-01/journey")

# Keep the full-app acceptance harness quick to compile; production retains its configured optimization.
target_compile_options(test_traceanalysisjourney PRIVATE $<$<CXX_COMPILER_ID:Clang,AppleClang,GNU>:-O0>)

# Particle tracer layer (PARTICLE_TRACER_PLAN_2026-12-09.md phase 5): a sidecar-backed layer in
# the 2D Results group that follows the results layer's frame cursor and survives a project
# save. Needs the project window and serializer, hence the whole app.
add_swmmvis_gui_test(test_particletracelayer
    test_particletracelayer.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_particletracelayer)
target_compile_definitions(test_particletracelayer PRIVATE
    PARTICLE_TRACE_LAYER_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/gui/data/output_particle_trace_layer")

# Particle Tracer dialog + controller: the four release geometry sources, the worker-thread run
# with progress and messages, cancel, and coexisting traces.
add_swmmvis_gui_test(test_particletracecontroller
    test_particletracecontroller.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_particletracecontroller)
target_compile_definitions(test_particletracecontroller PRIVATE
    PARTICLE_TRACE_CONTROLLER_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/gui/data/output_particle_trace_controller")

# The map's animation date/time box: style, toolbar checkbox, project save, Export Map.
add_swmmvis_gui_test(test_timeoverlay
    test_timeoverlay.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_timeoverlay)
target_compile_definitions(test_timeoverlay PRIVATE
    TIME_OVERLAY_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/time_overlay_2026-11-14")

# The map tool wheel (actions, tab ring, picking, keyboard, free placement, Export Map) and the
# playback strip that replaced the Animation tab (every option, contextual, View toggle).
add_swmmvis_gui_test(test_maptoolsoverlay
    test_maptoolsoverlay.cpp
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc # real icons in the screenshots
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_maptoolsoverlay)
target_compile_definitions(test_maptoolsoverlay PRIVATE
    MAP_TOOLS_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/map_tool_wheel_2026-12-02")

# The profile overlay's marker: drawn on the map and in 3D only while shown (profile plan P0).
add_swmmvis_gui_test(test_meshprofileoverlay
    test_meshprofileoverlay.cpp
    ${CMAKE_SOURCE_DIR}/src/map/meshprofileoverlay.cpp
    ${CMAKE_SOURCE_DIR}/include/map/meshprofileoverlay.h
    ${CMAKE_SOURCE_DIR}/include/map/mapoverlay.h)

# The map legend box: size, row positions, columns, item tree, ramp bars, undo.
add_swmmvis_gui_test(test_legendoverlay
    test_legendoverlay.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_legendoverlay)
target_compile_definitions(test_legendoverlay PRIVATE
    LEGEND_STYLING_DATA="${CMAKE_SOURCE_DIR}/tests/gui/data/legend_styling"
    LEGEND_STYLING_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/legend_styling_2026-11-15"
    LEGEND_CARD_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/legend_card_2026-12-19")

add_swmmvis_gui_test(test_resultssizechannel
    test_resultssizechannel.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_resultssizechannel)
target_compile_definitions(test_resultssizechannel PRIVATE
    RESULTS_SIZE_CHANNEL_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/results_size_channel_2026-10-17"
    RESULTS_SIZE_CHANNEL_FIXTURE="${CMAKE_SOURCE_DIR}/tests/data/styles/graduated_width_axis_legacy.json")
target_compile_options(test_resultssizechannel PRIVATE $<$<CXX_COMPILER_ID:Clang,AppleClang,GNU>:-O0>)

add_swmmvis_gui_test(test_results_species_classification
    test_results_species_classification.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_results_species_classification)
target_compile_definitions(test_results_species_classification PRIVATE
    RESULTS_SPECIES_CLASSIFICATION_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/results_species_classification_2026-11-21")
target_compile_options(test_results_species_classification PRIVATE $<$<CXX_COMPILER_ID:Clang,AppleClang,GNU>:-O0>)

add_swmmvis_gui_test(test_project_units_isolation
    test_project_units_isolation.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_project_units_isolation)
target_compile_definitions(test_project_units_isolation PRIVATE
    PROJECT_UNITS_ISOLATION_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/project_units_isolation_2026-11-21")
target_compile_options(test_project_units_isolation PRIVATE $<$<CXX_COMPILER_ID:Clang,AppleClang,GNU>:-O0>)

# Flow units & offset mode conversion audit (workplans/FLOW_UNITS_AND_OFFSET_MODE_CONVERSION_AUDIT_PLAN_2026-12-16.md).
add_swmmvis_gui_test(test_units_change_values
    test_units_change_values.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_units_change_values)
target_compile_definitions(test_units_change_values PRIVATE
    UNITS_CHANGE_GUI_DATA="${CMAKE_SOURCE_DIR}/tests/gui/data/units_change"
    UNITS_CHANGE_GUI_OUTPUT="${CMAKE_SOURCE_DIR}/tests/gui/data/out/units_audit")
target_compile_options(test_units_change_values PRIVATE $<$<CXX_COMPILER_ID:Clang,AppleClang,GNU>:-O0>)
# I5 surface sweep: the main window's surfaces show the project's units after each of the six flow
# units and both offset modes (scraped strings under tests/gui/data/out/units_audit/sweep/).
add_swmmvis_gui_test(test_units_surface_sweep
    test_units_surface_sweep.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_units_surface_sweep)
target_compile_definitions(test_units_surface_sweep PRIVATE
    UNITS_CHANGE_GUI_DATA="${CMAKE_SOURCE_DIR}/tests/gui/data/units_change"
    UNITS_CHANGE_GUI_OUTPUT="${CMAKE_SOURCE_DIR}/tests/gui/data/out/units_audit"
    UNITS_AUDIT_DATA="${CMAKE_SOURCE_DIR}/tests/gui/data/units_audit")
# I4 label lint (tests/tools/units_label_lint.py): fails on a hard-coded unit label that is in
# neither the audit baseline nor the allowlist.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_EXECUTABLE)
    add_test(NAME test_units_label_lint
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tests/tools/units_label_lint.py)
    # D4 raw-call lint (tests/tools/offset_raw_call_lint.py): every node-invert and link-end write
    # goes through linkoffsetdisplay::writeNodeInvert / writeLinkNodes.
    add_test(NAME test_offset_raw_call_lint
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tests/tools/offset_raw_call_lint.py)
endif()

# D4 (P2b): in ELEVATION mode a link keeps its elevation when its node's invert changes or an
# end is re-attached; undo restores invert and depths exactly; DEPTH mode is unchanged.
add_swmmvis_gui_test(test_elevation_offsets_follow_legacy
    test_elevation_offsets_follow_legacy.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_elevation_offsets_follow_legacy)
target_compile_definitions(test_elevation_offsets_follow_legacy PRIVATE
    ELEVATION_OFFSETS_DATA="${CMAKE_SOURCE_DIR}/tests/gui/data/elevation_offsets"
    ELEVATION_OFFSETS_OUTPUT="${CMAKE_SOURCE_DIR}/tests/gui/data/out/elevation_offsets")

add_swmmvis_gui_test(test_lid_node_layers
    test_lid_node_layers.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/models/lidnodelayermodel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/lidlayerdiagram.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/sectionview/sectiondiagram.cpp
)

add_swmmvis_gui_test(test_lid_treatment_editor
    test_lid_treatment_editor.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_lid_treatment_editor)

# Multiple-file Add actions exercise the actual main-window file dialogs.
add_swmmvis_gui_test(test_datasetmultiselect
    test_datasetmultiselect.cpp ${SWMMVIS_TEST_SOURCES} ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_datasetmultiselect)
set_tests_properties(test_datasetmultiselect PROPERTIES ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;SWMMVIS_DATASET_MULTISELECT_OUTPUT=${CMAKE_SOURCE_DIR}/workplans/artifacts/dataset_multiselect_2026-10-04/fixtures")

add_swmmvis_gui_test(test_channelburndialog
    test_channelburndialog.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_channelburndialog)
target_compile_definitions(test_channelburndialog PRIVATE
    CHANNEL_BURN_FIXTURE="${CMAKE_SOURCE_DIR}/examples/channel_burn_boundary/channel_burn_boundary.inp")

# Text layer persistence, typed feature references, screen-space collision
# placement, cancel/undo, and the layer manager/map tool.
add_swmmvis_gui_test(test_textlayers
    test_textlayers.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_textlayers)

add_swmmvis_gui_test(test_flowstreaks
    test_flowstreaks.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc)
swmmvis_link_full_app_deps(test_flowstreaks)
qt_add_shaders(test_flowstreaks "flowstreak_test_shaders"
    BATCHABLE
    PREFIX "/" BASE "${CMAKE_SOURCE_DIR}"
    FILES
        ${CMAKE_SOURCE_DIR}/resources/shaders/scalarfill.vert
        ${CMAKE_SOURCE_DIR}/resources/shaders/scalarfill.frag
        ${CMAKE_SOURCE_DIR}/resources/shaders/scalarband.vert
        ${CMAKE_SOURCE_DIR}/resources/shaders/scalarband.frag
        ${CMAKE_SOURCE_DIR}/resources/shaders/flowparticle.vert
        ${CMAKE_SOURCE_DIR}/resources/shaders/flowparticle.frag
        ${CMAKE_SOURCE_DIR}/resources/shaders/mapmask.frag)

# Shared checkpoint catalog, worker activation and actual Qt views.
add_swmmvis_gui_test(test_checkpointmodel
    test_checkpointmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/simulation/checkpointmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/simulation/checkpointworker.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/checkpointsdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/simulation/simulationrunner.cpp
    ${CMAKE_SOURCE_DIR}/src/io/lidstates.cpp
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dlivevariables.cpp
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/simulation/checkpointmodel.h
    ${CMAKE_SOURCE_DIR}/include/simulation/checkpointworker.h
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/checkpointsdialog.h
    ${CMAKE_SOURCE_DIR}/include/simulation/simulationrunner.h
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
)
target_link_libraries(test_checkpointmodel PRIVATE Qt6::Concurrent)

# Real project capture and status integration, using the same app sources.
add_swmmvis_gui_test(test_checkpointapplication
    test_checkpointapplication.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
swmmvis_link_full_app_deps(test_checkpointapplication)
set_property(TEST test_checkpointapplication APPEND PROPERTY ENVIRONMENT "QT_QUICK_BACKEND=software")

add_swmmvis_gui_test(test_simulationstatus_snow
    test_simulationstatus_snow.cpp
    ${CMAKE_SOURCE_DIR}/src/simulation/simulationstatusmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/include/simulation/simulationstatusmodel.h
)

# Hydrothermal GIS routes share the production sampler and exact heat row store.
add_swmmvis_gui_test(test_hydrothermalgis
    test_hydrothermalgis.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
)
swmmvis_link_full_app_deps(test_hydrothermalgis)
# test_terrain_display reads a raster this test writes.
set_tests_properties(test_hydrothermalgis PROPERTIES FIXTURES_SETUP hydrothermal_gis_rasters)

add_swmmvis_gui_test(test_twodbackendpolicy test_twodbackendpolicy.cpp)

# Native BE dispatch through the real worker, repeated runs and rejected
# unsupported physics. Persistent outputs are under the test working directory.
add_swmmvis_gui_test(test_implicit_fv_runner
    test_implicit_fv_runner.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_implicit_fv_runner)

set_property(TEST test_implicit_fv_runner APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_IMPLICIT_FIXTURE=${GUI_TEST_DATA_DIR}/implicit_backward_euler.inp")

# Docked plot content: lifecycle, tab isolation, activation and layout persistence.
add_swmmvis_gui_test(test_plotdock
    test_plotdock.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/panels/plotdock.h
    ${CMAKE_SOURCE_DIR}/src/ui/panels/plotdock.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/panels/plotpanelview.h
    ${CMAKE_SOURCE_DIR}/src/ui/panels/plotpanelview.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/dialoglayoutpersistence.cpp)

add_swmmvis_gui_test(test_plotpanels_integration
    test_plotpanels_integration.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc)
swmmvis_link_full_app_deps(test_plotpanels_integration)
set_property(TEST test_plotpanels_integration APPEND PROPERTY ENVIRONMENT "QT_QUICK_BACKEND=software")

# Phase 3a (2026-10-30): row editors for [2D_COVERAGES], [2D_LOADINGS],
# [2D_CURB_LENGTH], [2D_INITIAL_QUALITY], [GW_SOURCES], [GW_TRANSPORT_PARAMS],
# [GW_SORPTION], [GW_INITIAL_QUALITY] and [2D_AQUIFER_LINKS]. Model-level
# write/reopen round trips; files are kept under tests/output for review, and
# the Bellinge groundwater-quality example is opened read-only.
add_swmmvis_gui_test(test_gwqualityroweditors
    test_gwqualityroweditors.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/mesh2dsectionrowmodel.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/mesh2dsectionrowmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/mesh2dsectionroweditor.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/mesh2dsectionroweditor.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/mesh2dgwsourcemodel.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/mesh2dgwsourcemodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/mesh2dsurfacequalitydialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/mesh2dsurfacequalitydialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/mesh2dboundaryqualitymodel.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/mesh2dboundaryqualitymodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/mesh2daquifermodel.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/mesh2daquifermodel.cpp
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/src/assignment/groundwatertransportassignment.cpp
    ${CMAKE_SOURCE_DIR}/src/assignment/groundwaterassignment.cpp)
target_compile_definitions(test_gwqualityroweditors PRIVATE
    SWMMVIS_QUALITY_EDITORS_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/gw_quality_editors_2026-10-30"
    SWMMVIS_BELLINGE_GW_QUALITY_INP="${CMAKE_SOURCE_DIR}/examples/bellinge_2d_gw_quality/BellingeSWMM_v021_gw_quality.inp")

# Frozen ground (2026-11-17): the staged [FROZEN_GROUND] / [2D_FROZEN_GROUND] row model and
# its dialog. Edit, commit, write and reopen; files are kept under tests/output for review.
add_swmmvis_gui_test(test_frozengroundeditor
    test_frozengroundeditor.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/frozengroundrowmodel.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/frozengroundrowmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/frozengrounddialog.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/frozengrounddialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/mesh2dsectionrowmodel.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/mesh2dsectionrowmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/mesh2dsectionroweditor.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/mesh2dsectionroweditor.cpp
    ${CMAKE_SOURCE_DIR}/src/assignment/groundwatertransportassignment.cpp
    ${CMAKE_SOURCE_DIR}/src/assignment/groundwaterassignment.cpp)
target_compile_definitions(test_frozengroundeditor PRIVATE
    SWMMVIS_FROZEN_GROUND_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/frozen_ground_editor_2026-11-17")

# The 2D Groundwater dialog now also hosts the source, transport-row and
# conduit-link editors (same Phase 3a models).
target_sources(test_mesh2dgroundwaterdialog PRIVATE
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/mesh2dsectionrowmodel.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/mesh2dsectionrowmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/mesh2dsectionroweditor.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/mesh2dsectionroweditor.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/mesh2dgwsourcemodel.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/mesh2dgwsourcemodel.cpp
    ${CMAKE_SOURCE_DIR}/src/assignment/groundwatertransportassignment.cpp
    ${CMAKE_SOURCE_DIR}/src/assignment/groundwaterassignment.cpp)

# Phase 4A (2026-10-30, workplans/BELLINGE_GW_QUALITY_PHASE4A_AGENT_BRIEF_2026-10-30.md):
# derived groundwater variables (V1), live surface quality and groundwater
# fluxes (R3), groundwater map markers and tag categories (R7). Every test
# writes its decks, results and exports under one reviewable folder.
set(SWMMVIS_PHASE4A_OUTPUT_DIR "${CMAKE_SOURCE_DIR}/tests/output/gw_phase4a_2026-10-30")
add_swmmvis_gui_test(test_livesurfacevariables
    test_livesurfacevariables.cpp
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dlivevariables.cpp
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dderivedvariables.cpp
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dresultvector.cpp
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dh5reader.cpp
    ${CMAKE_SOURCE_DIR}/include/io/mesh2dh5reader.h)
target_include_directories(test_livesurfacevariables PRIVATE ${HDF5_INCLUDE_DIRS})
target_link_libraries(test_livesurfacevariables PRIVATE ${HDF5_C_LIBRARIES})
target_compile_definitions(test_livesurfacevariables PRIVATE
    SWMMVIS_PHASE4A_OUTPUT="${SWMMVIS_PHASE4A_OUTPUT_DIR}")

# AMR options page, decision D4: a cavity splice drops the mesh's [2D_REFINEMENT] tree.
add_swmmvis_gui_test(test_amr_cavity_tree
    test_amr_cavity_tree.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_amr_cavity_tree)

# G′2 of the 2D AMR program: the "Refinement level" scalar derived from an AMR
# DYNAMIC run's Mesh2_face_level (fixtures under one reviewable folder).
add_swmmvis_gui_test(test_mesh2drefinementlevel
    test_mesh2drefinementlevel.cpp
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dderivedvariables.cpp
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dresultvector.cpp
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dh5reader.cpp
    ${CMAKE_SOURCE_DIR}/include/io/mesh2dh5reader.h)
target_include_directories(test_mesh2drefinementlevel PRIVATE ${HDF5_INCLUDE_DIRS})
target_link_libraries(test_mesh2drefinementlevel PRIVATE ${HDF5_C_LIBRARIES})
target_compile_definitions(test_mesh2drefinementlevel PRIVATE
    SWMMVIS_AMR_G2_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/amr_g2_2026-12-20")

# V1 gate: derived groundwater variables through the saved/live sources, the
# map frame, cell series and the CSV/GeoTIFF exports (full app sources).
add_swmmvis_gui_test(test_mesh2dderivedvariables
    test_mesh2dderivedvariables.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_mesh2dderivedvariables)
target_compile_definitions(test_mesh2dderivedvariables PRIVATE
    SWMMVIS_PHASE4A_OUTPUT="${SWMMVIS_PHASE4A_OUTPUT_DIR}")

# R7: groundwater source / node-bed map markers read from the model engine,
# drawn and toggled through the mesh layer's sublayer, and mesh fill by TAG.
add_swmmvis_gui_test(test_gwmapmarkers
    test_gwmapmarkers.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_gwmapmarkers)
target_compile_definitions(test_gwmapmarkers PRIVATE
    SWMMVIS_PHASE4A_OUTPUT="${SWMMVIS_PHASE4A_OUTPUT_DIR}")

# R8: report viewer bookmarks for per-species aquifer blocks and the >10 %
# continuity banner naming the exceeding blocks.
add_swmmvis_gui_test(test_statusreportviewer
    test_statusreportviewer.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/statusreportdialog.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/statusreportdialog.h
    ${CMAKE_SOURCE_DIR}/src/io/rptparser.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/theme/iconfactory.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h)
target_link_libraries(test_statusreportviewer PRIVATE Qt6::Svg)
target_compile_definitions(test_statusreportviewer PRIVATE
    SWMMVIS_PHASE4A_OUTPUT="${SWMMVIS_PHASE4A_OUTPUT_DIR}")

# Phase 4B (2026-10-30, workplans/BELLINGE_GW_QUALITY_PHASE4B_AGENT_BRIEF_2026-10-30.md):
# V0 RunSpeciesCatalog, V6 Tabular Results / Statistics on descriptor series,
# R4 pollutant loads and cumulative mass, 2D region aggregates. Every test
# writes its decks, runs and CSV exports under one reviewable folder.
set(SWMMVIS_PHASE4B_OUTPUT_DIR "${CMAKE_SOURCE_DIR}/tests/output/tables_statistics_loads_2026-10-30")
add_swmmvis_gui_test(test_runspeciescatalog
    test_runspeciescatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/results/runspeciescatalog.cpp
    ${CMAKE_SOURCE_DIR}/include/results/runspeciescatalog.h
    ${CMAKE_SOURCE_DIR}/src/layers/speciesattributes.cpp)
target_compile_definitions(test_runspeciescatalog PRIVATE
    PHASE4B_OUTPUT="${SWMMVIS_PHASE4B_OUTPUT_DIR}")

# Loads against the .rpt load summaries, integration rule, region aggregates
# against hand sums, and the result table (missing -> blank, CSV units/status).
add_swmmvis_gui_test(test_resultseriestables
    test_resultseriestables.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/pollutantload.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/pollutantload.h
    ${CMAKE_SOURCE_DIR}/include/plot/seriesintegration.h
    ${CMAKE_SOURCE_DIR}/src/results/meshregionaggregate.cpp
    ${CMAKE_SOURCE_DIR}/include/results/meshregionaggregate.h
    ${CMAKE_SOURCE_DIR}/src/results/resulttable.cpp
    ${CMAKE_SOURCE_DIR}/include/results/resulttable.h
    ${CMAKE_SOURCE_DIR}/src/plot/resultdescriptor.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/plotattribute.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/speciesattributes.cpp)
target_compile_definitions(test_resultseriestables PRIVATE
    PHASE4B_OUTPUT="${SWMMVIS_PHASE4B_OUTPUT_DIR}")

# The dialogs over a real run (full app): hydraulic characterization, species
# and load columns, 2D cell / region tables, pickers, menu reachability.
# Review G-08 — report summary tables: engine capture, the saved file, dashboard tabs.
add_swmmvis_gui_test(test_summarytables
    test_summarytables.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_summarytables)

add_swmmvis_gui_test(test_resultstablesdialogs
    test_resultstablesdialogs.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_resultstablesdialogs)
target_compile_definitions(test_resultstablesdialogs PRIVATE
    PHASE4B_OUTPUT="${SWMMVIS_PHASE4B_OUTPUT_DIR}")

# Phase 3b (2026-10-31, workplans/BELLINGE_GW_QUALITY_PHASE3B_AGENT_BRIEF_2026-10-31.md):
# spatial assignment of [2D_COVERAGES]/[2D_LOADINGS]/[2D_CURB_LENGTH]/
# [2D_INITIAL_QUALITY]/[GW_INITIAL_QUALITY]/[GW_SOURCES] rows from the cell
# selection, feature layers and rasters. Service-level gates (zonal shares,
# CELL/TAG rows, rollback, point sources, save/reopen) plus dialog journeys in
# test_groundwaterassigndialog. Every file lands in one reviewable folder.
set(SWMMVIS_SPATIAL_ASSIGNMENT_OUTPUT_DIR
    "${CMAKE_SOURCE_DIR}/tests/output/spatial_assignment_2026-10-31")
add_swmmvis_gui_test(test_spatialassignment
    test_spatialassignment.cpp
    ${CMAKE_SOURCE_DIR}/include/assignment/spatialassignment.h
    ${CMAKE_SOURCE_DIR}/src/assignment/spatialassignment.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/dialogs/mesh2dsectionrowmodel.h
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/mesh2dsectionrowmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/assignment/groundwatertransportassignment.cpp
    ${CMAKE_SOURCE_DIR}/src/assignment/groundwaterassignment.cpp
    ${CMAKE_SOURCE_DIR}/src/assignment/meshassignmentsampling.cpp
    ${CMAKE_SOURCE_DIR}/src/assignment/rasterfluxintegration.cpp
    ${CMAKE_SOURCE_DIR}/src/mesh/dtmsampler.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/naturalnbinterpolator.cpp
    ${meshkit_SOURCE_DIR}/src/mesh/meshinfil.cpp)
target_link_libraries(test_spatialassignment PRIVATE meshkit::core_qt GDAL::GDAL predicates_lib)
target_compile_definitions(test_spatialassignment PRIVATE
    SWMMVIS_SPATIAL_ASSIGNMENT_OUTPUT="${SWMMVIS_SPATIAL_ASSIGNMENT_OUTPUT_DIR}")
set_property(TEST test_groundwaterassigndialog APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_SPATIAL_ASSIGNMENT_OUTPUT=${SWMMVIS_SPATIAL_ASSIGNMENT_OUTPUT_DIR}")

# Groundwater dock: zones equal the engine's rows, coloring, two-way selection, drags, undo, save and
# reopen. Every file lands in one reviewable folder.
add_swmmvis_gui_test(test_groundwaterpanel
    test_groundwaterpanel.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_groundwaterpanel)
set_property(TEST test_groundwaterpanel APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_GROUNDWATER_PANEL_OUTPUT=${CMAKE_SOURCE_DIR}/tests/output/groundwater_panel_2026-12-19")

# Opt-in timing of the dock on a real mesh (SWMMVIS_GROUNDWATER_LARGE_MODEL); skips otherwise.
add_swmmvis_gui_test(test_groundwaterpanel_large
    test_groundwaterpanel_large.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_groundwaterpanel_large)
set_property(TEST test_groundwaterpanel_large APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_GROUNDWATER_PANEL_OUTPUT=${CMAKE_SOURCE_DIR}/tests/output/groundwater_panel_2026-12-19")

# Features and Chemistry of the dock write the rows the 2D Groundwater tables write.
add_swmmvis_gui_test(test_groundwaterpages
    test_groundwaterpages.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_groundwaterpages)
set_property(TEST test_groundwaterpages APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_GROUNDWATER_PANEL_OUTPUT=${CMAKE_SOURCE_DIR}/tests/output/groundwater_panel_2026-12-19")

# 2D result sublayers (2026-10-31, workplans/BELLINGE_GW_QUALITY_RESULT_SUBLAYERS_BRIEF_2026-10-31.md):
# every catalog variable becomes a hidden sublayer grouped under Surface /
# Groundwater headings; no frame reads while hidden; tree headings, collapse
# and within-group drags; project JSON keeps choices and older projects
# auto-populate; live -> saved keeps checked rows. Fixtures land in one
# reviewable folder.
add_swmmvis_gui_test(test_resultsublayers
    test_resultsublayers.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_resultsublayers)
target_compile_definitions(test_resultsublayers PRIVATE
    SWMMVIS_RESULT_SUBLAYERS_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/result_sublayers_2026-10-31")

# Unified 2D results rendering (2026-11-01, workplans/UNIFIED_2D_RESULTS_RENDERING_PLAN_2026-10-31.md):
# vector pairing and no component rows, derived magnitude and unsaturated
# column average, independent scalar displays, defaults, the depth/velocity
# rows driving the optimized passes, old-project migration, vector geometry
# and the scene graph drawing every scalar display at once.
add_swmmvis_gui_test(test_unified2dresults
    test_unified2dresults.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_unified2dresults)
target_compile_definitions(test_unified2dresults PRIVATE
    SWMMVIS_UNIFIED_2D_RESULTS_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/unified_2d_results_2026-11-01")

# Style controls of the 2D mesh / results sublayers reach what is drawn (QSG and
# QPainter), the Layer Styling dock rules write only the edited field, and the
# vector page grays what a mode ignores (style→render gap audit, 2026-11-13).
add_swmmvis_gui_test(test_2dstyle_render_gaps
    test_2dstyle_render_gaps.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_2dstyle_render_gaps)
target_compile_definitions(test_2dstyle_render_gaps PRIVATE
    SWMMVIS_STYLE_GAPS_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/style_render_gaps_2026-11-13")

# Mesh cell-data styling (workplans/MESH_CELL_DATA_STYLING_AND_CENTROID_RELATION_2026-12-03.md):
# the attribute catalog mirrors the cell table, category overrides and hidden categories reach
# the renderer, quantile edges use the attribute's samples, the legend lists the fill rows,
# cell labels appear at close zoom, and the Cell Fill tab writes the style.
add_swmmvis_gui_test(test_meshcellstyling
    test_meshcellstyling.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshcellstyling)
set_property(TEST test_meshcellstyling APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_MESH_CELL_STYLING_OUTPUT=${CMAKE_SOURCE_DIR}/tests/gui/data/output_meshcellstyling")

# Mesh style rows, Phase 1 (workplans/MESH_STYLE_ROWS_2026-12-03.md): the edge and vertex
# attribute catalogs mirror their tables, the per-domain attribute caches hold several keys at
# once, cell values average onto vertices by area for contouring, and the edge / vertex
# providers read boundary conditions, geometry, tags and coupling.
add_swmmvis_gui_test(test_meshattributeproviders
    test_meshattributeproviders.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshattributeproviders)
set_property(TEST test_meshattributeproviders APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_MESH_ATTRIBUTE_PROVIDERS_OUTPUT=${CMAKE_SOURCE_DIR}/tests/gui/data/output_meshattributeproviders")

# Mesh style rows, Phase 3 (workplans/MESH_STYLE_ROWS_2026-12-03.md): the mesh layer owns any
# number of cell / edge / vertex rows (added, removed, grouped, saved and restored by id), the
# first rows keep the legacy ids the rules and the attribute table pin, and a pre-row project's
# band and isoline sublayers fold into the first cell row's displays.
add_swmmvis_gui_test(test_meshrows
    test_meshrows.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshrows)
set_property(TEST test_meshrows APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_MESH_ROWS_OUTPUT=${CMAKE_SOURCE_DIR}/tests/gui/data/output_meshrows"
    "SWMMVIS_MESH_ROWS_DATA=${CMAKE_SOURCE_DIR}/tests/gui/data/meshrows")

# Subcatchments that deliver to 2D mesh cells (workplans/ROOF_SUBCATCHMENT_GUI_PLAN_2026-12-24.md):
# delivery dialog, Outlet picker, map, checks before a save, roofs from a building layer.
add_swmmvis_gui_test(test_roofdelivery
    test_roofdelivery.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_roofdelivery)
set_tests_properties(test_roofdelivery PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SWMMVIS_GUI_TEST_DATA=${GUI_TEST_DATA_DIR}")

# Mesh style rows, Phase 4 (workplans/MESH_STYLE_ROWS_2026-12-03.md): the QSG renderer draws
# every cell / edge / vertex row through its own node group and cache in row order, cell rows
# contour elevation or any numeric attribute, edge and vertex rows color and size by an
# attribute, removed rows lose their nodes, and the CPU fallback honors the same toggles.
add_swmmvis_gui_test(test_meshrowrendering
    test_meshrowrendering.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_meshrowrendering)
set_property(TEST test_meshrowrendering APPEND PROPERTY ENVIRONMENT
    "SWMMVIS_MESH_ROW_RENDERING_OUTPUT=${CMAKE_SOURCE_DIR}/tests/gui/data/output_meshrowrendering")

# Review E-05 (workplans/GUI_COMPREHENSIVE_REVIEW_2026-11-12.md): renaming a
# pollutant must keep the co-pollutant links that name it through the next
# saveToEngine (the rename used to leave them on the old name, saved as none).
add_swmmvis_gui_test(test_pollutantregistry_rename
    test_pollutantregistry_rename.cpp
    ${CMAKE_SOURCE_DIR}/include/pollutant/pollutantprovider.h
    ${CMAKE_SOURCE_DIR}/src/pollutant/pollutantprovider.cpp
    ${CMAKE_SOURCE_DIR}/include/pollutant/pollutantregistry.h
    ${CMAKE_SOURCE_DIR}/src/pollutant/pollutantregistry.cpp
)

# Review E-05 follow-ups: an aquifer's ET pattern and a custom inlet's capture
# curve are stored by name; a pattern/curve rename (and a pattern delete) must
# reach the cached providers or the next save writes the stale name back.
add_swmmvis_gui_test(test_dataobject_reference_follow
    test_dataobject_reference_follow.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_dataobject_reference_follow)

# Stream I2 (owner 2026-12-11): an imagery layer's surface in the 3D view (SceneSurface on the
# layer; the "Drape on" drop-down in the Symbology tab and the Layer Styling dock for XYZ, WMTS
# and WMS layers; the project file; a layer not shown in 3D leaves the globe). Project files go
# to tests/output/globe3d/imagery_surface.
add_swmmvis_gui_test(test_imagery_surface
    test_imagery_surface.cpp
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_imagery_surface)
target_compile_definitions(test_imagery_surface PRIVATE
    SWMMVIS_GLOBE_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/globe3d/imagery_surface")

# Axis label checks (tests/gui/chart_axis_labels.h) write each chart's tick labels and a grab
# here for review.
foreach(_axis_label_test test_pattern_editor_dialog test_timeseries_edit_chart_view
        test_rainfallvisualizationdialog test_plotpanels_integration test_utctimeaxis
        test_curve_editor_dialog test_resultstablesdialogs)
    target_compile_definitions(${_axis_label_test} PRIVATE
        AXIS_FORMATS_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/axis_formats_2026-12-06")
endforeach()

# Storage unit footprints from [POLYGONS] (T3a, engine #262): the layer, both 2D map renderers and
# a CRS reprojection. The fixture is the engine's EPA SWMM 5.2.4 layout fixture; the copy without
# ST1's footprint and the painter images stay in the output dir for review.
add_swmmvis_gui_test(test_storagefootprints
    test_storagefootprints.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_storagefootprints)
target_compile_definitions(test_storagefootprints PRIVATE
    STORAGE_FOOTPRINTS_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/storage_footprints_2026-12-14")

# Scenario management S5 in the main window: History › Compare with… shows the compare bar over the
# map, its overlay and the Changes dock; the map's and the changes' selections follow each other;
# Zoom to frames a change; Revert this change puts one object back and reloads the window. Work
# files go to tests/output/scenario_app_wiring.
add_swmmvis_gui_test(test_scenario_app_wiring
    test_scenario_app_wiring.cpp
    scenario_fixture.h
    control_actions_fixture.h
    patch_fixture.h
    combine_fixture.h
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_scenario_app_wiring)
target_compile_definitions(test_scenario_app_wiring PRIVATE
    SCENARIO_APP_MODEL="${CMAKE_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
    SCENARIO_APP_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/scenario_app_wiring")
set_tests_properties(test_scenario_app_wiring PROPERTIES TIMEOUT 300)

# Scenario management G12: a tool's edit in a scenario of its own, through the calls behind the
# SDK's IScenarioService and through Use in model…'s "Apply in a new scenario". Work files and
# settings go to tests/output/tool_scenarios.
add_swmmvis_gui_test(test_tool_scenarios
    test_tool_scenarios.cpp
    scenario_fixture.h
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_tool_scenarios)
target_compile_definitions(test_tool_scenarios PRIVATE
    SCENARIO_TEST_MODEL="${CMAKE_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
    TOOL_SCENARIOS_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/tool_scenarios")
set_tests_properties(test_tool_scenarios PROPERTIES TIMEOUT 300)

# Scenario management S10: the mockups' screens built from the fixture scripted in
# tests/gui/data/scenario_fixture and captured, light and dark, into
# tests/verification/scenario_mgmt_2026-12-19 beside the design's images (phase 3's screens into
# tests/verification/scenario_mgmt_2026-12-20); the docks and bars take the shared accessibility
# checks. The fixture's projects go to tests/output/scenario_conformance.
add_swmmvis_gui_test(test_scenario_conformance
    test_scenario_conformance.cpp
    scenario_fixture.h
    patch_fixture.h
    data/scenario_fixture/mockup_fixture.h
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc # the ribbon's and docks' real icons
)
swmmvis_link_full_app_deps(test_scenario_conformance)
target_compile_definitions(test_scenario_conformance PRIVATE
    SCENARIO_CONFORMANCE_MODEL="${CMAKE_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
    SCENARIO_CONFORMANCE_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/scenario_conformance"
    SCENARIO_CONFORMANCE_CAPTURES="${CMAKE_SOURCE_DIR}/tests/verification/scenario_mgmt_2026-12-19"
    SCENARIO_PHASE3_CAPTURES="${CMAKE_SOURCE_DIR}/tests/verification/scenario_mgmt_2026-12-20")
set_tests_properties(test_scenario_conformance PROPERTIES TIMEOUT 300)

# 3D globe viewer P2.4 (owner's answer to R1): documents open in the 3D Scene, so every gui test
# pins the 2D Canvas, which is what they test. A test of the 3D Scene chooses it itself.
get_property(_swmmvis_gui_tests DIRECTORY PROPERTY TESTS)
foreach(_swmmvis_gui_test IN LISTS _swmmvis_gui_tests)
    set_property(TEST ${_swmmvis_gui_test} APPEND PROPERTY ENVIRONMENT "SWMMVIS_MAP_RENDERER=2d")
endforeach()
# Scenario management G6-G8: the change overlay (a render check per change kind), the compare
# bar's chips (each hides only its kind), the Changes table with CSV and Markdown exports compared
# with golden files, and the Change details panel following the selection. Renders, exports and
# light and dark captures go to tests/output/scenario_change_views for the conformance review.
add_swmmvis_gui_test(test_scenario_change_views
    test_scenario_change_views.cpp
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariohistory.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariohistory.cpp
    ${CMAKE_SOURCE_DIR}/include/history/revisiongraphmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/revisiongraphmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariolistmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariolistmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/changesetmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/changesetmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/patchdigest.h
    ${CMAKE_SOURCE_DIR}/src/history/patchdigest.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenarioservice.h
    ${CMAKE_SOURCE_DIR}/src/history/scenarioservice.cpp
    ${CMAKE_SOURCE_DIR}/include/map/mapoverlay.h
    ${CMAKE_SOURCE_DIR}/include/map/scenariochangesoverlay.h
    ${CMAKE_SOURCE_DIR}/src/map/scenariochangesoverlay.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/panels/changestyle.h
    ${CMAKE_SOURCE_DIR}/include/ui/panels/scenariochangespanel.h
    ${CMAKE_SOURCE_DIR}/src/ui/panels/scenariochangespanel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/panels/changedetailspanel.h
    ${CMAKE_SOURCE_DIR}/src/ui/panels/changedetailspanel.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/panels/scenariocomparebar.h
    ${CMAKE_SOURCE_DIR}/src/ui/panels/scenariocomparebar.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/widgets/maplegendcard.h
    ${CMAKE_SOURCE_DIR}/src/ui/widgets/maplegendcard.cpp
)
target_link_libraries(test_scenario_change_views PRIVATE Qt6::Concurrent)
target_compile_definitions(test_scenario_change_views PRIVATE
    SCENARIO_VIEWS_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/scenario_change_views"
    SCENARIO_VIEWS_GOLDEN="${CMAKE_SOURCE_DIR}/tests/gui/data/scenario_changes")
# Scenario management G11: the automatic baseline (the nearest earlier run, or the one a user
# keeps), the deltas of two runs in display units, the map overlay, the result deltas bar and a
# kept run as a plot source (checked against its .out), on a project whose runs name their
# writers as SWMMVis does. The project, renders and light and
# dark captures go to tests/output/result_deltas for review.
add_swmmvis_gui_test(test_result_deltas
    test_result_deltas.cpp
    scenario_fixture.h
    ${CMAKE_SOURCE_DIR}/include/core/unitsystem.h
    ${CMAKE_SOURCE_DIR}/src/core/unitsystem.cpp
    ${CMAKE_SOURCE_DIR}/include/history/resultdeltamodel.h
    ${CMAKE_SOURCE_DIR}/src/history/resultdeltamodel.cpp
    ${CMAKE_SOURCE_DIR}/include/map/mapoverlay.h
    ${CMAKE_SOURCE_DIR}/include/map/resultdeltasoverlay.h
    ${CMAKE_SOURCE_DIR}/src/map/resultdeltasoverlay.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/panels/resultdeltasbar.h
    ${CMAKE_SOURCE_DIR}/src/ui/panels/resultdeltasbar.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/panels/changestyle.h
    ${CMAKE_SOURCE_DIR}/include/history/scenariohistory.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariohistory.cpp
    ${CMAKE_SOURCE_DIR}/include/history/revisiongraphmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/revisiongraphmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenariolistmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariolistmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/changesetmodel.h
    ${CMAKE_SOURCE_DIR}/src/history/changesetmodel.cpp
    ${CMAKE_SOURCE_DIR}/include/history/patchdigest.h
    ${CMAKE_SOURCE_DIR}/src/history/patchdigest.cpp
    ${CMAKE_SOURCE_DIR}/include/history/scenarioservice.h
    ${CMAKE_SOURCE_DIR}/src/history/scenarioservice.cpp
    ${CMAKE_SOURCE_DIR}/include/history/engineobjectdescriber.h
    ${CMAKE_SOURCE_DIR}/src/history/engineobjectdescriber.cpp
    ${CMAKE_SOURCE_DIR}/include/render/colorramp.h
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
    ${CMAKE_SOURCE_DIR}/include/plot/gpkgrunlayer.h
    ${CMAKE_SOURCE_DIR}/src/plot/gpkgrunlayer.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/reportseries.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/pollutantload.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/resultdescriptor.cpp
    ${CMAKE_SOURCE_DIR}/src/layers/speciesattributes.cpp
    ${CMAKE_SOURCE_DIR}/src/plot/plotattribute.cpp
    ${CMAKE_SOURCE_DIR}/include/ui/theme/thememanager.h
    ${CMAKE_SOURCE_DIR}/src/ui/theme/thememanager.cpp
)
target_link_libraries(test_result_deltas PRIVATE Qt6::Concurrent)
target_compile_definitions(test_result_deltas PRIVATE
    SCENARIO_TEST_MODEL="${CMAKE_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
    RESULT_DELTAS_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/result_deltas")
set_tests_properties(test_result_deltas PROPERTIES TIMEOUT 300)
# The optional series of [REPORT] SERIES (RDII by unit hydrograph group, buildup and washoff by land
# use): one run's .out and GeoPackage list and give the same series. The model and its results go
# to tests/output/report_series for review.
add_swmmvis_gui_test(test_reportseries
    test_reportseries.cpp
    scenario_fixture.h
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES})
swmmvis_link_full_app_deps(test_reportseries)
target_compile_definitions(test_reportseries PRIVATE
    REPORT_SERIES_MODEL="${CMAKE_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
    REPORT_SERIES_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/report_series")
set_tests_properties(test_reportseries PROPERTIES TIMEOUT 300)
# Scenario management G11: SimulationRunner keeps a native run of a GeoPackage project in its
# history when asked (run actor and run writers), and keeps nothing otherwise. The projects and
# run files go to tests/output/run_recording for review.
add_swmmvis_gui_test(test_run_recording
    test_run_recording.cpp
    scenario_fixture.h
    ${CMAKE_SOURCE_DIR}/include/history/scenariohistory.h
    ${CMAKE_SOURCE_DIR}/src/history/scenariohistory.cpp
    ${CMAKE_SOURCE_DIR}/include/simulation/simulationrunner.h
    ${CMAKE_SOURCE_DIR}/src/simulation/simulationrunner.cpp
    ${CMAKE_SOURCE_DIR}/src/io/mesh2dlivevariables.cpp
    ${CMAKE_SOURCE_DIR}/src/io/lidstates.cpp
    ${CMAKE_SOURCE_DIR}/include/core/preferencesmanager.h
    ${CMAKE_SOURCE_DIR}/src/core/preferencesmanager.cpp
    ${CMAKE_SOURCE_DIR}/src/render/colorramp.cpp
)
target_link_libraries(test_run_recording PRIVATE Qt6::Concurrent)
target_compile_definitions(test_run_recording PRIVATE
    SCENARIO_TEST_MODEL="${CMAKE_SOURCE_DIR}/examples/site_drainage/site_drainage_model.inp"
    RUN_RECORDING_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/run_recording")
set_tests_properties(test_run_recording PROPERTIES TIMEOUT 300)

# The manual-figure driver selects before a dock's action when a row asks for it
# ("hostSelectFirst": profiles open in a dock tab). Output in tests/output/figurecapture_dockselect.
add_swmmvis_gui_test(test_figurecapture_dockselect
    test_figurecapture_dockselect.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
    ${CMAKE_SOURCE_DIR}/resources/swmmvis.qrc)
swmmvis_link_full_app_deps(test_figurecapture_dockselect)
target_compile_definitions(test_figurecapture_dockselect PRIVATE
    FIGCAP_TEST_OUTPUT="${CMAKE_SOURCE_DIR}/tests/output/figurecapture_dockselect")

# Objects picked one after another (the Object Browser's pushes to the selection bus) keep that
# order on the model layer, so Plot Profile starts at the first-picked node.
add_swmmvis_gui_test(test_selection_pick_order
    test_selection_pick_order.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_selection_pick_order)

# A selection change on the map replaces only the objects the map owns: curves, time series and
# mesh cells selected in other panels stay selected (owner's choice, 2026-12-24).
add_swmmvis_gui_test(test_selection_map_keeps_others
    test_selection_map_keeps_others.cpp
    ${SWMMVIS_TEST_SOURCES}
    ${SWMMVIS_TEST_EXTRA_SOURCES}
)
swmmvis_link_full_app_deps(test_selection_map_keeps_others)
