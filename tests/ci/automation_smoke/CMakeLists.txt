# SPDX-License-Identifier: GPL-3.0-or-later
#
# The bundled SWMMVis Automation in an installed SWMMVis (request 4h): the plugin loads, the §4
# example script and a sample tool run. Builds the plugin's own test driver against the installed
# GUI SDK, so it loads beside the plugin, and runs the plugin's in-application scenarios section4
# and tools-run with its runner, offscreen, with settings kept in each run's folder. The runner
# also checks that a run leaves the bundled Python runtime unchanged.
#
#   cmake -S tests/ci/automation_smoke -B <build> -DCMAKE_PREFIX_PATH="<installed SDK>;<Qt>"
#         -DSWMMVIS_APP=<installed SWMMVis executable>
#         -DSWMMVIS_AUTOMATION_SOURCE=<the pinned openswmm.gui.python checkout>
#         -DSWMMVIS_QT_PLATFORM_PLUGINS=<Qt plugins/platforms with the offscreen plugin>
#   cmake --build <build> --config Release && ctest --test-dir <build> -C Release
cmake_minimum_required(VERSION 3.21)
project(SwmmvisAutomationSmoke LANGUAGES CXX)

set(SWMMVIS_APP "" CACHE FILEPATH "Installed SWMMVis executable")
set(SWMMVIS_AUTOMATION_SOURCE "" CACHE PATH "openswmm.gui.python checkout the app bundles")
set(SWMMVIS_QT_PLATFORM_PLUGINS "" CACHE PATH "Qt platforms plugin folder with the offscreen plugin")
set(SWMMVIS_SMOKE_EVIDENCE "${CMAKE_BINARY_DIR}/evidence" CACHE PATH "Where each run's files go")
foreach(_path SWMMVIS_APP SWMMVIS_AUTOMATION_SOURCE SWMMVIS_QT_PLATFORM_PLUGINS)
    if(NOT EXISTS "${${_path}}")
        message(FATAL_ERROR "Set ${_path} to an existing path (now '${${_path}}')")
    endif()
endforeach()
set(_runner "${SWMMVIS_AUTOMATION_SOURCE}/tests/app/run_app_test.cmake")
if(NOT EXISTS "${_runner}")
    message(FATAL_ERROR "${SWMMVIS_AUTOMATION_SOURCE} has no tests/app/run_app_test.cmake")
endif()

find_package(OpenSWMMVisSdk 1.13 CONFIG REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Widgets Network)

# The plugin and its runtime, where SWMMVis installs them (see the root CMakeLists.txt).
get_filename_component(_executable_dir "${SWMMVIS_APP}" DIRECTORY)
set(_plugin_dir "${_executable_dir}/plugins/gui")
if(APPLE)
    get_filename_component(_contents "${_executable_dir}" DIRECTORY)
    set(_runtime_dir "${_contents}/Resources/swmmvis_python")
else()
    set(_runtime_dir "${_plugin_dir}/swmmvis_python")
endif()
foreach(_path _plugin_dir _runtime_dir)
    if(NOT IS_DIRECTORY "${${_path}}")
        message(FATAL_ERROR "The installed SWMMVis has no ${${_path}}")
    endif()
endforeach()

openswmmvis_add_extension(automation_test_driver
    ID org.hydrocouple.swmmvis.python.test-driver CAPTION "Automation test driver"
    VERSION 1.0.0 VENDOR "HydroCouple" LICENSE "GPL-3.0-or-later"
    SOURCES "${SWMMVIS_AUTOMATION_SOURCE}/tests/app/driver.cpp")
target_compile_features(automation_test_driver PRIVATE cxx_std_20)
# One folder for every configuration: the runner puts it on SWMMVIS_GUI_EXTENSION_PATH.
set_target_properties(automation_test_driver PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/test-plugins>"
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/test-plugins>")

enable_testing()
set(_common
    "-DAPP=${SWMMVIS_APP}"
    "-DPLUGIN_DIR=${_plugin_dir}"
    "-DDRIVER_DIR=${CMAKE_BINARY_DIR}/test-plugins"
    "-DRUNTIME_DIR=${_runtime_dir}"
    "-DQT_PLATFORM_PLUGINS=${SWMMVIS_QT_PLATFORM_PLUGINS}"
    "-DMODEL=${SWMMVIS_AUTOMATION_SOURCE}/tests/data/weir_model.inp")
add_test(NAME automation_section4_in_app COMMAND "${CMAKE_COMMAND}" ${_common}
    "-DEVIDENCE=${SWMMVIS_SMOKE_EVIDENCE}/section4"
    -DSCENARIO=section4 -DTIMEOUT=300
    "-DSCRIPT=${SWMMVIS_AUTOMATION_SOURCE}/tests/scripts/section4_example.py"
    -P "${_runner}")
set_tests_properties(automation_section4_in_app PROPERTIES TIMEOUT 360)
add_test(NAME automation_tools_run_in_app COMMAND "${CMAKE_COMMAND}" ${_common}
    "-DEVIDENCE=${SWMMVIS_SMOKE_EVIDENCE}/tools-run"
    -DSCENARIO=tools-run -DTIMEOUT=600
    "-DSCRIPTS=${SWMMVIS_AUTOMATION_SOURCE}/tests/scripts"
    -P "${_runner}")
set_tests_properties(automation_tools_run_in_app PROPERTIES TIMEOUT 660)
