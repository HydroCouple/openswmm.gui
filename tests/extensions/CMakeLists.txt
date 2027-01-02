find_package(Qt6 REQUIRED COMPONENTS Test)
find_package(Python3 QUIET COMPONENTS Interpreter)
get_target_property(_sdk_qmake Qt6::qmake IMPORTED_LOCATION)
execute_process(COMMAND "${_sdk_qmake}" -query QT_INSTALL_PLUGINS
    OUTPUT_VARIABLE _sdk_qt_plugins OUTPUT_STRIP_TRAILING_WHITESPACE)
set(OpenSWMMVisSdk_MANIFEST "${CMAKE_BINARY_DIR}/sdk/sdk-manifest.json")
include("${PROJECT_SOURCE_DIR}/cmake/OpenSWMMVisExtension.cmake")
openswmmvis_add_extension(sdk_conformance
    ID org.openswmm.conformance CAPTION "SDK conformance" VERSION 1.0.0
    SOURCES conformance.cpp)
openswmmvis_add_extension(sdk_failed_initialize
    ID org.openswmm.failed CAPTION "Failed initialization" VERSION 1.0.0
    SOURCES conformance.cpp)
target_compile_definitions(sdk_failed_initialize PRIVATE SDK_CONFORMANCE_FAIL=1)
foreach(_target sdk_conformance sdk_failed_initialize)
    set_target_properties(${_target} PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${_target}"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${_target}")
endforeach()
add_executable(test_gui_extensions test_extensions.cpp)
set_target_properties(test_gui_extensions PROPERTIES AUTOMOC ON)
target_link_libraries(test_gui_extensions PRIVATE openswmmvis_extensions Qt6::Test)
target_compile_definitions(test_gui_extensions PRIVATE
    SDK_CONFORMANCE_DIRECTORY="$<TARGET_FILE_DIR:sdk_conformance>"
    SDK_FAILED_DIRECTORY="$<TARGET_FILE_DIR:sdk_failed_initialize>"
    SDK_AI_DATA_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/ai/data"
    SDK_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/extension_sdk_2026-10")
add_dependencies(test_gui_extensions sdk_conformance sdk_failed_initialize)
# The plugin catalogue (Tools → Plugins → Browse): its reader, models and request rules.
# No network: every request goes to a stand-in that counts it and answers from the fixture.
add_executable(test_registry test_registry.cpp registrytestsupport.h)
set_target_properties(test_registry PROPERTIES AUTOMOC ON)
# OpenSSL signs the fixtures the signature cases need, with a published test key.
target_link_libraries(test_registry PRIVATE openswmmvis_extensions Qt6::Test OpenSSL::Crypto)
target_compile_definitions(test_registry PRIVATE
    REGISTRY_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/data/registry/index.json"
    REGISTRY_OUTPUT_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/output/registry/service")
add_test(NAME test_registry COMMAND test_registry)
set_tests_properties(test_registry PROPERTIES LABELS "gui;sdk;registry"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
# The strict ZIP reader a downloaded plugin archive is unpacked with: what it unpacks and every
# kind of archive it refuses. Each archive is built by the test; zlib packs their data.
add_executable(test_strictzip test_strictzip.cpp ziptestsupport.h)
set_target_properties(test_strictzip PROPERTIES AUTOMOC ON)
target_link_libraries(test_strictzip PRIVATE openswmmvis_extensions Qt6::Test ZLIB::ZLIB)
target_compile_definitions(test_strictzip PRIVATE
    STRICTZIP_OUTPUT_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/output/registry/strictzip")
add_test(NAME test_strictzip COMMAND test_strictzip)
set_tests_properties(test_strictzip PROPERTIES LABELS "gui;sdk;registry"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
# An installation from the plugin catalogue: each of its checks with a package it must refuse.
# No network: the stand-in answers every request from archives the tests build in memory.
add_executable(test_registryinstaller test_registryinstaller.cpp registrytestsupport.h ziptestsupport.h)
set_target_properties(test_registryinstaller PROPERTIES AUTOMOC ON)
target_link_libraries(test_registryinstaller PRIVATE openswmmvis_extensions Qt6::Test OpenSSL::Crypto ZLIB::ZLIB)
target_compile_definitions(test_registryinstaller PRIVATE
    REGISTRY_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/data/registry/index.json"
    REGISTRY_OUTPUT_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/output/registry/installer"
    SDK_CONFORMANCE_LIBRARY="$<TARGET_FILE:sdk_conformance>"
    SDK_CONFORMANCE_METADATA="${CMAKE_CURRENT_BINARY_DIR}/sdk_conformance-metadata/plugin.json"
    PACKAGE_TOOL="${PROJECT_SOURCE_DIR}/packaging/sdk/component_package.py"
    PACKAGE_TOOL_PYTHON="$<$<BOOL:${Python3_Interpreter_FOUND}>:${Python3_EXECUTABLE}>")
# The load gate is tried on a real extension library: the SDK's conformance plugin.
add_dependencies(test_registryinstaller sdk_conformance)
add_test(NAME test_registryinstaller COMMAND test_registryinstaller)
set_tests_properties(test_registryinstaller PROPERTIES LABELS "gui;sdk;registry"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
add_executable(test_gui_extension_events test_events.cpp)
set_target_properties(test_gui_extension_events PROPERTIES AUTOMOC ON)
target_link_libraries(test_gui_extension_events PRIVATE openswmmvis_extensions Qt6::Test)
openswmmvis_add_event_adapter(test_gui_extension_events)
target_compile_definitions(test_gui_extension_events PRIVATE
    SDK_EVENT_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/extension_events_2026-10/ev1/core")
add_test(NAME test_gui_extension_events COMMAND test_gui_extension_events)
set_tests_properties(test_gui_extension_events PROPERTIES LABELS "gui;sdk;events"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
add_executable(test_gui_extension_stateevents test_stateevents.cpp)
set_target_properties(test_gui_extension_stateevents PROPERTIES AUTOMOC ON)
target_link_libraries(test_gui_extension_stateevents PRIVATE openswmmvis_extensions Qt6::Test)
target_compile_definitions(test_gui_extension_stateevents PRIVATE
    SDK_STATE_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/extension_events_2026-10/ev2/core")
add_test(NAME test_gui_extension_stateevents COMMAND test_gui_extension_stateevents)
set_tests_properties(test_gui_extension_stateevents PROPERTIES LABELS "gui;sdk;lifecycle"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
add_executable(test_gui_extension_viewevents test_viewevents.cpp)
set_target_properties(test_gui_extension_viewevents PROPERTIES AUTOMOC ON)
target_link_libraries(test_gui_extension_viewevents PRIVATE openswmmvis_extensions Qt6::Test)
openswmmvis_add_view_adapter(test_gui_extension_viewevents)
target_compile_definitions(test_gui_extension_viewevents PRIVATE
    SDK_VIEW_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/extension_events_2026-10/ev3/core")
add_test(NAME test_gui_extension_viewevents COMMAND test_gui_extension_viewevents)
set_tests_properties(test_gui_extension_viewevents PROPERTIES LABELS "gui;sdk;views"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
add_executable(test_gui_extension_activityevents test_activityevents.cpp)
set_target_properties(test_gui_extension_activityevents PROPERTIES AUTOMOC ON)
target_link_libraries(test_gui_extension_activityevents PRIVATE openswmmvis_extensions Qt6::Test)
openswmmvis_add_activity_adapter(test_gui_extension_activityevents)
target_compile_definitions(test_gui_extension_activityevents PRIVATE
    SDK_ACTIVITY_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/extension_events_2026-10/ev4/core")
add_test(NAME test_gui_extension_activityevents COMMAND test_gui_extension_activityevents)
set_tests_properties(test_gui_extension_activityevents PROPERTIES LABELS "gui;sdk;activity"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
foreach(_activity_test jobs ui)
    if(_activity_test STREQUAL "jobs")
        set(_activity_source test_jobactivity.cpp)
        set(_activity_macro SDK_JOB_ACTIVITY_VERIFICATION_DIRECTORY)
    else()
        set(_activity_source test_activityui.cpp)
        set(_activity_macro SDK_UI_ACTIVITY_VERIFICATION_DIRECTORY)
    endif()
    set(_activity_target test_gui_extension_activity_${_activity_test})
    add_executable(${_activity_target} ${_activity_source})
    set_target_properties(${_activity_target} PROPERTIES AUTOMOC ON)
    target_link_libraries(${_activity_target} PRIVATE openswmmvis_extensions Qt6::Test)
    target_compile_definitions(${_activity_target} PRIVATE
        ${_activity_macro}="${PROJECT_SOURCE_DIR}/tests/verification/extension_events_2026-10/ev4/${_activity_test}")
    add_test(NAME ${_activity_target} COMMAND ${_activity_target})
    set_tests_properties(${_activity_target} PROPERTIES LABELS "gui;sdk;activity"
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
endforeach()
add_executable(test_gui_extension_activity_consumers test_activityconsumers.cpp)
set_target_properties(test_gui_extension_activity_consumers PROPERTIES AUTOMOC ON)
target_link_libraries(test_gui_extension_activity_consumers PRIVATE openswmmvis_extensions Qt6::Test)
target_compile_definitions(test_gui_extension_activity_consumers PRIVATE
    SDK_ACTIVITY_CONSUMER_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/extension_events_2026-10/ev4/consumers")
add_test(NAME test_gui_extension_activity_consumers COMMAND test_gui_extension_activity_consumers)
set_tests_properties(test_gui_extension_activity_consumers PROPERTIES LABELS "gui;sdk;activity"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
target_sources(test_gui_extensions PRIVATE
    ${PROJECT_SOURCE_DIR}/include/ui/toolbars/compacttoolbarcontroller.h
    ${PROJECT_SOURCE_DIR}/src/ui/toolbars/compacttoolbarcontroller.cpp)

# Consumer-local primitive values; the generic host has no Python or adapter runtime dependency.
add_executable(test_gui_extension_values test_valueevents.cpp
    ${PROJECT_SOURCE_DIR}/examples/extensions/values/ValueEventAdapter.hpp
    ${PROJECT_SOURCE_DIR}/examples/extensions/values/ValueEventAdapter.cpp)
set_target_properties(test_gui_extension_values PROPERTIES AUTOMOC ON)
target_include_directories(test_gui_extension_values PRIVATE
    ${PROJECT_SOURCE_DIR}/examples/extensions/values)
target_link_libraries(test_gui_extension_values PRIVATE openswmmvis_extensions Qt6::Test)
target_compile_definitions(test_gui_extension_values PRIVATE
    SDK_VALUE_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/extension_events_2026-10/ev5/values")
add_test(NAME test_gui_extension_values COMMAND test_gui_extension_values)
set_tests_properties(test_gui_extension_values PROPERTIES LABELS "gui;sdk;values"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

add_executable(test_gui_extension_progress test_progress.cpp)
set_target_properties(test_gui_extension_progress PROPERTIES AUTOMOC ON)
target_link_libraries(test_gui_extension_progress PRIVATE openswmmvis_extensions Qt6::Test)
target_compile_definitions(test_gui_extension_progress PRIVATE
    SDK_PROGRESS_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/extension_progress_2026-10-27/core")
add_test(NAME test_gui_extension_progress COMMAND test_gui_extension_progress)
set_tests_properties(test_gui_extension_progress PROPERTIES LABELS "gui;sdk;progress"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

openswmmvis_add_extension(sdk_model_conformance
    ID org.openswmm.model-conformance CAPTION "Model conformance" VERSION 1.0.0
    SOURCES modelconformance.cpp REQUIRES_ENGINE_ABI)
target_link_libraries(sdk_model_conformance PRIVATE openswmm_engine Qt6::Network)
target_compile_definitions(sdk_model_conformance PRIVATE
    SDK_AI_DATA_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/ai/data")
set_target_properties(sdk_model_conformance PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/sdk_model_conformance"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/sdk_model_conformance")
set(_sdk_model_evidence "${PROJECT_SOURCE_DIR}/tests/verification/extension_sdk_2026-10/model")
file(MAKE_DIRECTORY "${_sdk_model_evidence}")
configure_file(data/model.inp "${_sdk_model_evidence}/model.inp" COPYONLY)
configure_file(data/boundary.geojson "${_sdk_model_evidence}/boundary.geojson" COPYONLY)
file(WRITE "${_sdk_model_evidence}/settings-scope.json"
    "{\"defaults\":{\"outDir\":\"${_sdk_model_evidence}\"},\"figures\":[]}")
add_test(NAME test_gui_extension_models COMMAND "${CMAKE_COMMAND}"
    "-DAPP=$<TARGET_FILE:SWMMVis>"
    "-DPLUGIN_DIR=$<TARGET_FILE_DIR:sdk_model_conformance>"
    "-DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/data"
    "-DQT_PLATFORM_PLUGINS=${_sdk_qt_plugins}/platforms"
    "-DEVIDENCE=${_sdk_model_evidence}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/run_model_test.cmake")
set_tests_properties(test_gui_extension_models PROPERTIES LABELS "gui;sdk;integration"
    TIMEOUT 90)
# The engine example built from the installed SDK alone (no engine package), then run in the
# real application with the conformance plugin: lease read, private snapshot run, one image.
execute_process(COMMAND "${_sdk_qmake}" -query QT_INSTALL_PREFIX
    OUTPUT_VARIABLE _sdk_qt_prefix OUTPUT_STRIP_TRAILING_WHITESPACE)
string(REPLACE ";" "$<SEMICOLON>" _sdk_osx_architectures "${CMAKE_OSX_ARCHITECTURES}")
add_test(NAME test_gui_extension_engine_sdk COMMAND "${CMAKE_COMMAND}"
    "-DBUILD_DIR=${CMAKE_BINARY_DIR}" "-DCONFIG=$<CONFIG>"
    "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/engine_sdk"
    "-DEVIDENCE=${PROJECT_SOURCE_DIR}/tests/verification/extension_engine_run_results_2026-12/r1/engine_sdk"
    "-DQT_PREFIX=${_sdk_qt_prefix}" "-DGENERATOR=${CMAKE_GENERATOR}"
    "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}" "-DOSX_ARCHITECTURES=${_sdk_osx_architectures}"
    "-DAPP=$<TARGET_FILE:SWMMVis>"
    "-DPLUGIN_DIR=$<TARGET_FILE_DIR:sdk_model_conformance>"
    "-DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/data"
    "-DQT_PLATFORM_PLUGINS=${_sdk_qt_plugins}/platforms"
    "-DMODEL_TEST_SCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/run_model_test.cmake"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/run_engine_sdk_test.cmake")
set_tests_properties(test_gui_extension_engine_sdk PROPERTIES LABELS "gui;sdk;integration"
    TIMEOUT 300)
# The SDK alone (SWMMVIS_SDK_ONLY), as a plugin repository's CI builds it, against the same engine
# package: its install must carry the engine component with the application's engine ABI tag.
add_test(NAME test_gui_extension_sdk_only_engine COMMAND "${CMAKE_COMMAND}"
    "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}" "-DCONFIG=$<CONFIG>"
    "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/sdk_only_engine"
    "-DEVIDENCE=${PROJECT_SOURCE_DIR}/tests/verification/extension_sdk_only_engine_2026-12"
    "-DQT_PREFIX=${_sdk_qt_prefix}" "-DENGINE_DIR=${OPENSWMMENGINE_INSTALL_DIR}"
    "-DAPP_MANIFEST=${OpenSWMMVisSdk_MANIFEST}" "-DGENERATOR=${CMAKE_GENERATOR}"
    "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}" "-DOSX_ARCHITECTURES=${_sdk_osx_architectures}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/run_sdk_only_engine_test.cmake")
set_tests_properties(test_gui_extension_sdk_only_engine PROPERTIES LABELS "gui;sdk;integration"
    TIMEOUT 300)
# The runs example built from the installed SDK alone, then run in the real application with the
# conformance plugin: a non-interactive snapshot run and the files it wrote.
add_test(NAME test_gui_extension_runs_sdk COMMAND "${CMAKE_COMMAND}"
    "-DBUILD_DIR=${CMAKE_BINARY_DIR}" "-DCONFIG=$<CONFIG>"
    "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/runs_sdk"
    "-DEVIDENCE=${PROJECT_SOURCE_DIR}/tests/verification/extension_engine_run_results_2026-12/r2/runs_sdk"
    "-DQT_PREFIX=${_sdk_qt_prefix}" "-DGENERATOR=${CMAKE_GENERATOR}"
    "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}" "-DOSX_ARCHITECTURES=${_sdk_osx_architectures}"
    "-DAPP=$<TARGET_FILE:SWMMVis>"
    "-DPLUGIN_DIR=$<TARGET_FILE_DIR:sdk_model_conformance>"
    "-DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/data"
    "-DQT_PLATFORM_PLUGINS=${_sdk_qt_plugins}/platforms"
    "-DMODEL_TEST_SCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/run_model_test.cmake"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/run_runs_sdk_test.cmake")
set_tests_properties(test_gui_extension_runs_sdk PROPERTIES LABELS "gui;sdk;integration"
    TIMEOUT 300)
# The results example built from the installed SDK alone, then run in the real application with
# the conformance plugin: a run's output attached to the map and read on a worker.
add_test(NAME test_gui_extension_results_sdk COMMAND "${CMAKE_COMMAND}"
    "-DBUILD_DIR=${CMAKE_BINARY_DIR}" "-DCONFIG=$<CONFIG>"
    "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/results_sdk"
    "-DEVIDENCE=${PROJECT_SOURCE_DIR}/tests/verification/extension_engine_run_results_2026-12/r3/results_sdk"
    "-DQT_PREFIX=${_sdk_qt_prefix}" "-DGENERATOR=${CMAKE_GENERATOR}"
    "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}" "-DOSX_ARCHITECTURES=${_sdk_osx_architectures}"
    "-DAPP=$<TARGET_FILE:SWMMVis>"
    "-DPLUGIN_DIR=$<TARGET_FILE_DIR:sdk_model_conformance>"
    "-DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/data"
    "-DQT_PLATFORM_PLUGINS=${_sdk_qt_plugins}/platforms"
    "-DMODEL_TEST_SCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/run_model_test.cmake"
    -DEXAMPLE=results -DMODULE=results_example -DHEADER=IResultsReader.hpp
    -DCONSUMER=RESULTS_PLUGIN_DIR
    -P "${CMAKE_CURRENT_SOURCE_DIR}/run_runs_sdk_test.cmake")
set_tests_properties(test_gui_extension_results_sdk PROPERTIES LABELS "gui;sdk;integration"
    TIMEOUT 300)
# The AI example (IAiConnections) built from the installed SDK alone, then run in the real
# application: a streamed reply and a tool call in each format, from a server inside the test.
add_test(NAME test_gui_extension_ai_sdk COMMAND "${CMAKE_COMMAND}"
    "-DBUILD_DIR=${CMAKE_BINARY_DIR}" "-DCONFIG=$<CONFIG>"
    "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/ai_sdk"
    "-DEVIDENCE=${PROJECT_SOURCE_DIR}/tests/verification/extension_ai_2026-12/ai_sdk"
    "-DQT_PREFIX=${_sdk_qt_prefix}" "-DGENERATOR=${CMAKE_GENERATOR}"
    "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}" "-DOSX_ARCHITECTURES=${_sdk_osx_architectures}"
    "-DAPP=$<TARGET_FILE:SWMMVis>"
    "-DPLUGIN_DIR=$<TARGET_FILE_DIR:sdk_model_conformance>"
    "-DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/data"
    "-DQT_PLATFORM_PLUGINS=${_sdk_qt_plugins}/platforms"
    "-DMODEL_TEST_SCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/run_model_test.cmake"
    -DEXAMPLE=ai -DMODULE=ai_example -DHEADER=IAiConnections.hpp
    -DCONSUMER=AI_PLUGIN_DIR
    -P "${CMAKE_CURRENT_SOURCE_DIR}/run_runs_sdk_test.cmake")
set_tests_properties(test_gui_extension_ai_sdk PROPERTIES LABELS "gui;sdk;integration"
    TIMEOUT 300)
# The child process network example (IProcessNetworkSettings) built from the installed SDK alone;
# test_gui_extensions checks the capability's values.
add_test(NAME test_gui_extension_process_sdk COMMAND "${CMAKE_COMMAND}"
    "-DBUILD_DIR=${CMAKE_BINARY_DIR}" "-DCONFIG=$<CONFIG>"
    "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/process_sdk"
    "-DEVIDENCE=${PROJECT_SOURCE_DIR}/tests/verification/extension_engine_run_results_2026-12/s8/process_sdk"
    "-DQT_PREFIX=${_sdk_qt_prefix}" "-DGENERATOR=${CMAKE_GENERATOR}"
    "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}" "-DOSX_ARCHITECTURES=${_sdk_osx_architectures}"
    -DBUILD_ONLY=ON -DEXAMPLE=process -DMODULE=process_example
    -DHEADER=IProcessNetworkSettings.hpp
    -P "${CMAKE_CURRENT_SOURCE_DIR}/run_runs_sdk_test.cmake")
set_tests_properties(test_gui_extension_process_sdk PROPERTIES LABELS "gui;sdk" TIMEOUT 300)
# The run participant example (IRunParticipants) built from the installed SDK alone;
# test_gui_extension_models and test_extensionrunparticipants check the capability.
add_test(NAME test_gui_extension_participants_sdk COMMAND "${CMAKE_COMMAND}"
    "-DBUILD_DIR=${CMAKE_BINARY_DIR}" "-DCONFIG=$<CONFIG>"
    "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/participants_sdk"
    "-DEVIDENCE=${PROJECT_SOURCE_DIR}/tests/verification/extension_engine_run_results_2026-12/r4/participants_sdk"
    "-DQT_PREFIX=${_sdk_qt_prefix}" "-DGENERATOR=${CMAKE_GENERATOR}"
    "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}" "-DOSX_ARCHITECTURES=${_sdk_osx_architectures}"
    -DBUILD_ONLY=ON -DEXAMPLE=participants -DMODULE=participants_example
    -DHEADER=IRunParticipants.hpp
    -P "${CMAKE_CURRENT_SOURCE_DIR}/run_runs_sdk_test.cmake")
set_tests_properties(test_gui_extension_participants_sdk PROPERTIES LABELS "gui;sdk" TIMEOUT 300)
# The model files example (IModelFiles) built from the installed SDK alone;
# test_gui_extension_models and test_extensionmodelfiles check the capability.
add_test(NAME test_gui_extension_modelfiles_sdk COMMAND "${CMAKE_COMMAND}"
    "-DBUILD_DIR=${CMAKE_BINARY_DIR}" "-DCONFIG=$<CONFIG>"
    "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/modelfiles_sdk"
    "-DEVIDENCE=${PROJECT_SOURCE_DIR}/tests/verification/extension_model_files_2026-12/modelfiles_sdk"
    "-DQT_PREFIX=${_sdk_qt_prefix}" "-DGENERATOR=${CMAKE_GENERATOR}"
    "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}" "-DOSX_ARCHITECTURES=${_sdk_osx_architectures}"
    -DBUILD_ONLY=ON -DEXAMPLE=modelfiles -DMODULE=modelfiles_example
    -DHEADER=IModelFiles.hpp
    -P "${CMAKE_CURRENT_SOURCE_DIR}/run_runs_sdk_test.cmake")
set_tests_properties(test_gui_extension_modelfiles_sdk PROPERTIES LABELS "gui;sdk" TIMEOUT 300)
# The status bar example (IStatusBarItems) built from the installed SDK alone;
# test_gui_extensions checks the capability.
add_test(NAME test_gui_extension_statusbar_sdk COMMAND "${CMAKE_COMMAND}"
    "-DBUILD_DIR=${CMAKE_BINARY_DIR}" "-DCONFIG=$<CONFIG>"
    "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/statusbar_sdk"
    "-DEVIDENCE=${PROJECT_SOURCE_DIR}/tests/verification/extension_status_bar_2026-12/statusbar_sdk"
    "-DQT_PREFIX=${_sdk_qt_prefix}" "-DGENERATOR=${CMAKE_GENERATOR}"
    "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}" "-DOSX_ARCHITECTURES=${_sdk_osx_architectures}"
    -DBUILD_ONLY=ON -DEXAMPLE=statusbar -DMODULE=statusbar_example
    -DHEADER=IStatusBarItems.hpp
    -P "${CMAKE_CURRENT_SOURCE_DIR}/run_runs_sdk_test.cmake")
set_tests_properties(test_gui_extension_statusbar_sdk PROPERTIES LABELS "gui;sdk" TIMEOUT 300)
add_test(NAME test_gui_extensions COMMAND test_gui_extensions)
set_tests_properties(test_gui_extensions PROPERTIES LABELS "gui;sdk"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
if(SWMMVIS_TEST_ENV)
    set_tests_properties(test_gui_extensions test_gui_extension_models test_gui_extension_events test_gui_extension_stateevents test_gui_extension_viewevents test_gui_extension_activityevents test_gui_extension_activity_jobs test_gui_extension_activity_ui test_gui_extension_activity_consumers test_gui_extension_values test_gui_extension_progress test_gui_extension_engine_sdk test_gui_extension_runs_sdk PROPERTIES
        ENVIRONMENT_MODIFICATION "${SWMMVIS_TEST_ENV}")
endif()

# Preferences → Extensions → Installed: the page over ExtensionManager's records, with the
# conformance and failing fixtures; settings under tests/verification for review.
add_executable(test_gui_extensions_installed_page test_installed_extensions_page.cpp
    ${PROJECT_SOURCE_DIR}/include/ui/dialogs/installedextensionspage.h
    ${PROJECT_SOURCE_DIR}/src/ui/dialogs/installedextensionspage.cpp)
set_target_properties(test_gui_extensions_installed_page PROPERTIES AUTOMOC ON)
target_include_directories(test_gui_extensions_installed_page PRIVATE ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(test_gui_extensions_installed_page PRIVATE openswmmvis_extensions Qt6::Test
    Qt6::Widgets)
target_compile_definitions(test_gui_extensions_installed_page PRIVATE
    SDK_CONFORMANCE_DIRECTORY="$<TARGET_FILE_DIR:sdk_conformance>"
    SDK_FAILED_DIRECTORY="$<TARGET_FILE_DIR:sdk_failed_initialize>"
    SDK_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/extensions_in_preferences_2026-12-08")
add_dependencies(test_gui_extensions_installed_page sdk_conformance sdk_failed_initialize)
add_test(NAME test_gui_extensions_installed_page COMMAND test_gui_extensions_installed_page)
set_tests_properties(test_gui_extensions_installed_page PROPERTIES LABELS "gui;sdk"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
if(SWMMVIS_TEST_ENV)
    set_tests_properties(test_gui_extensions_installed_page PROPERTIES
        ENVIRONMENT_MODIFICATION "${SWMMVIS_TEST_ENV}")
endif()

add_executable(test_gui_extension_toolbox test_toolbox.cpp)
set_target_properties(test_gui_extension_toolbox PROPERTIES AUTOMOC ON)
target_link_libraries(test_gui_extension_toolbox PRIVATE openswmmvis_extensions Qt6::Test)
target_compile_definitions(test_gui_extension_toolbox PRIVATE
    SDK_TOOLBOX_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/toolbox_2026-10-31/core")
add_test(NAME test_gui_extension_toolbox COMMAND test_gui_extension_toolbox)
set_tests_properties(test_gui_extension_toolbox PROPERTIES LABELS "gui;sdk;toolbox"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

add_executable(test_gui_extension_toolruns test_toolruns.cpp)
set_target_properties(test_gui_extension_toolruns PROPERTIES AUTOMOC ON)
target_link_libraries(test_gui_extension_toolruns PRIVATE openswmmvis_extensions Qt6::Test)
target_compile_definitions(test_gui_extension_toolruns PRIVATE
    SDK_TOOLRUNS_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/toolbox_2026-10-31/runs")
add_test(NAME test_gui_extension_toolruns COMMAND test_gui_extension_toolruns)
set_tests_properties(test_gui_extension_toolruns PROPERTIES LABELS "gui;sdk;toolbox"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

add_executable(test_gui_extension_sharedribbon test_sharedribbon.cpp
    ${PROJECT_SOURCE_DIR}/include/plugins/extensionsharedribbon.h
    ${PROJECT_SOURCE_DIR}/src/plugins/extensionsharedribbon.cpp
    ${PROJECT_SOURCE_DIR}/include/ui/toolbars/compacttoolbarcontroller.h
    ${PROJECT_SOURCE_DIR}/src/ui/toolbars/compacttoolbarcontroller.cpp
    ${PROJECT_SOURCE_DIR}/include/ui/toolbars/ribbongroup.h
    ${PROJECT_SOURCE_DIR}/src/ui/toolbars/ribbongroup.cpp
    ${PROJECT_SOURCE_DIR}/include/ui/toolbars/ribboncompactor.h
    ${PROJECT_SOURCE_DIR}/src/ui/toolbars/ribboncompactor.cpp
    ${PROJECT_SOURCE_DIR}/include/ui/toolbars/ribbonsplitbutton.h
    ${PROJECT_SOURCE_DIR}/src/ui/toolbars/ribbonsplitbutton.cpp)
set_target_properties(test_gui_extension_sharedribbon PROPERTIES AUTOMOC ON)
target_link_libraries(test_gui_extension_sharedribbon PRIVATE openswmmvis_extensions Qt6::Test)
target_compile_definitions(test_gui_extension_sharedribbon PRIVATE
    SDK_SHARED_RIBBON_VERIFICATION_DIRECTORY="${PROJECT_SOURCE_DIR}/tests/verification/optional_ribbon_2026-10-31/shared")
# The bundled precipitation component, when this build has one.
if(TARGET openswmm_data_noaa)
    target_compile_definitions(test_gui_extension_sharedribbon PRIVATE
        SDK_DATA_NOAA_MODULE="$<TARGET_FILE:openswmm_data_noaa>")
    add_dependencies(test_gui_extension_sharedribbon openswmm_data_noaa)
else()
    target_compile_definitions(test_gui_extension_sharedribbon PRIVATE SDK_DATA_NOAA_MODULE="")
endif()
add_test(NAME test_gui_extension_sharedribbon COMMAND test_gui_extension_sharedribbon)
set_tests_properties(test_gui_extension_sharedribbon PROPERTIES LABELS "gui;sdk;ribbon"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
