# @file run_runs_sdk_test.cmake
# @brief Build the runs (or results) example from the installed SDK alone, then run it in SWMMVis.
# @details Installs the GuiSdk component into WORK, configures and builds the installed example
# with only the SDK and Qt visible, then runs the model conformance plugin with the example loaded
# (run_model_test.cmake). Logs go to EVIDENCE/consumer-runs/<id>/; model runs go to
# EVIDENCE/runs/<id>/. EXAMPLE, MODULE, HEADER and CONSUMER name another installed example, its
# module, an SDK header it needs and the run_model_test.cmake variable that loads it; they default
# to the runs example. With BUILD_ONLY the example is built and not run, so APP, PLUGIN_DIR,
# FIXTURES and MODEL_TEST_SCRIPT are not needed.
# @author Caleb Buahin <caleb.buahin@gmail.com>
# @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.

set(_required_values BUILD_DIR WORK EVIDENCE QT_PREFIX)
if(NOT BUILD_ONLY)
    list(APPEND _required_values APP PLUGIN_DIR FIXTURES MODEL_TEST_SCRIPT)
endif()
foreach(_required ${_required_values})
    if(NOT ${_required})
        message(FATAL_ERROR "run_runs_sdk_test.cmake needs -D${_required}")
    endif()
endforeach()
if(NOT CONFIG)
    set(CONFIG Release)
endif()
if(NOT EXAMPLE)
    set(EXAMPLE runs)
    set(MODULE runs_example)
    set(HEADER IModelRuns.hpp)
    set(CONSUMER RUNS_PLUGIN_DIR)
endif()
string(RANDOM LENGTH 12 ALPHABET 0123456789abcdef _run_id)
set(_logs "${EVIDENCE}/consumer-runs/${_run_id}")
file(MAKE_DIRECTORY "${_logs}")
file(WRITE "${EVIDENCE}/last-consumer-run.txt" "${_logs}\n")
file(REMOVE_RECURSE "${WORK}")
set(_sdk "${WORK}/sdk")

# Run one command; on failure stop with the tail of its log.
function(_step name)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE _result
        OUTPUT_FILE "${_logs}/${name}.log" ERROR_FILE "${_logs}/${name}.log")
    if(NOT _result EQUAL 0)
        file(READ "${_logs}/${name}.log" _log)
        string(LENGTH "${_log}" _length)
        if(_length GREATER 6000)
            math(EXPR _start "${_length} - 6000")
            string(SUBSTRING "${_log}" ${_start} -1 _log)
        endif()
        message(FATAL_ERROR "${name} failed (${_result}):\n${_log}\nLogs: ${_logs}")
    endif()
endfunction()

_step(install "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --config "${CONFIG}"
    --component GuiSdk --prefix "${_sdk}")
if(NOT EXISTS "${_sdk}/include/openswmmvis/sdk/${HEADER}")
    message(FATAL_ERROR "The installed SDK has no ${HEADER}. Logs: ${_logs}")
endif()

# Only the SDK and Qt are visible to the consumer. Qt comes through Qt6_DIR so that the prefix
# path, a list, holds the SDK alone.
set(_consumer_args -G "${GENERATOR}" -DCMAKE_BUILD_TYPE=${CONFIG} "-DCMAKE_PREFIX_PATH=${_sdk}"
    "-DQt6_DIR=${QT_PREFIX}/lib/cmake/Qt6"
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF)
if(CXX_COMPILER)
    list(APPEND _consumer_args "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}")
endif()
if(OSX_ARCHITECTURES)
    list(APPEND _consumer_args "-DCMAKE_OSX_ARCHITECTURES=${OSX_ARCHITECTURES}")
endif()
_step(configure "${CMAKE_COMMAND}" -E env --unset=CMAKE_PREFIX_PATH --unset=OpenSWMMEngine_DIR
    "${CMAKE_COMMAND}" -S "${_sdk}/share/openswmmvis-sdk/examples/${EXAMPLE}" -B "${WORK}/example"
    ${_consumer_args})
_step(build "${CMAKE_COMMAND}" --build "${WORK}/example" --config "${CONFIG}")
file(GLOB_RECURSE _modules "${WORK}/example/*${MODULE}.so" "${WORK}/example/*${MODULE}.dll")
list(LENGTH _modules _module_count)
if(NOT _module_count EQUAL 1)
    message(FATAL_ERROR "Expected one ${MODULE} module, found: ${_modules}")
endif()
get_filename_component(_module_dir "${_modules}" DIRECTORY)
if(BUILD_ONLY)
    message(STATUS "The ${EXAMPLE} example built from the installed SDK. Logs: ${_logs}")
    return()
endif()

_step(model-test "${CMAKE_COMMAND}" "-DAPP=${APP}" "-DPLUGIN_DIR=${PLUGIN_DIR}"
    "-D${CONSUMER}=${_module_dir}" "-DFIXTURES=${FIXTURES}"
    "-DQT_PLATFORM_PLUGINS=${QT_PLATFORM_PLUGINS}" "-DEVIDENCE=${EVIDENCE}"
    -P "${MODEL_TEST_SCRIPT}")
message(STATUS "The ${EXAMPLE} example built from the installed SDK and passed in SWMMVis. Logs: ${_logs}")
