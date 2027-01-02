# @file run_engine_sdk_test.cmake
# @brief Build the engine example from the installed SDK alone, then run it inside SWMMVis.
# @details Installs the GuiSdk component into WORK, checks that it carries engine headers and no
# engine library, configures and builds the installed engine example with only the SDK and Qt on
# CMAKE_PREFIX_PATH, checks that a manifest/header engine ABI mismatch fails at configure time,
# then runs the model conformance plugin with the example loaded (run_model_test.cmake). Logs go
# to EVIDENCE/consumer-runs/<id>/; model runs go to EVIDENCE/runs/<id>/.
# @author Caleb Buahin <caleb.buahin@gmail.com>
# @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.

foreach(_required BUILD_DIR WORK EVIDENCE QT_PREFIX APP PLUGIN_DIR FIXTURES MODEL_TEST_SCRIPT)
    if(NOT ${_required})
        message(FATAL_ERROR "run_engine_sdk_test.cmake needs -D${_required}")
    endif()
endforeach()
if(NOT CONFIG)
    set(CONFIG Release)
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

# The SDK carries the engine's public headers and must not carry an engine library.
if(NOT EXISTS "${_sdk}/include/openswmmvis/engine/openswmm/engine/openswmm_engine.h")
    message(FATAL_ERROR "The installed SDK has no engine headers. Logs: ${_logs}")
endif()
file(GLOB_RECURSE _engine_libraries "${_sdk}/*openswmm.engine*.dylib" "${_sdk}/*openswmm.engine*.so*"
    "${_sdk}/*openswmm.engine*.dll")
if(_engine_libraries)
    message(FATAL_ERROR "The installed SDK ships an engine library: ${_engine_libraries}")
endif()

# Only the SDK and Qt are visible to the consumer: no engine package, no registries.
# Qt comes through Qt6_DIR so that the prefix path, a list, holds the SDK alone.
set(_consumer_args -G "${GENERATOR}" -DCMAKE_BUILD_TYPE=${CONFIG} "-DCMAKE_PREFIX_PATH=${_sdk}"
    "-DQt6_DIR=${QT_PREFIX}/lib/cmake/Qt6"
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF)
if(CXX_COMPILER)
    list(APPEND _consumer_args "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}")
endif()
if(OSX_ARCHITECTURES)
    list(APPEND _consumer_args "-DCMAKE_OSX_ARCHITECTURES=${OSX_ARCHITECTURES}")
endif()
set(_env "${CMAKE_COMMAND}" -E env --unset=CMAKE_PREFIX_PATH --unset=OpenSWMMEngine_DIR)
set(_example "${_sdk}/share/openswmmvis-sdk/examples/engine")
_step(configure ${_env} "${CMAKE_COMMAND}" -S "${_example}" -B "${WORK}/example" ${_consumer_args})
_step(build "${CMAKE_COMMAND}" --build "${WORK}/example" --config "${CONFIG}")
file(GLOB_RECURSE _modules "${WORK}/example/*engine_example.so" "${WORK}/example/*engine_example.dll")
list(LENGTH _modules _module_count)
if(NOT _module_count EQUAL 1)
    message(FATAL_ERROR "Expected one engine_example module, found: ${_modules}")
endif()
get_filename_component(_module_dir "${_modules}" DIRECTORY)

if(CMAKE_HOST_APPLE)
    # One image: the module must name the engine by its @rpath install name, never by a path.
    _step(otool otool -L "${_modules}")
    file(READ "${_logs}/otool.log" _otool)
    string(REGEX MATCHALL "[^\t\n ]*openswmm\\.engine[^\t\n ]*" _references "${_otool}")
    list(FILTER _references EXCLUDE REGEX "^${_modules}:?$")
    if(NOT _references MATCHES "^@rpath/libopenswmm\\.engine\\.[0-9]+\\.dylib$")
        message(FATAL_ERROR "engine_example must reference @rpath/libopenswmm.engine.<n>.dylib only; "
            "found: ${_references}")
    endif()
endif()

# A manifest whose engine ABI differs from the SDK's engine headers must fail at configure time.
file(COPY "${_sdk}/" DESTINATION "${WORK}/sdk-mismatch")
set(_manifest "${WORK}/sdk-mismatch/lib/cmake/OpenSWMMVisSdk/sdk-manifest.json")
if(NOT EXISTS "${_manifest}")
    file(GLOB_RECURSE _manifest "${WORK}/sdk-mismatch/*/sdk-manifest.json")
endif()
file(READ "${_manifest}" _json)
string(JSON _json SET "${_json}" engineAbiTag "\"openswmm-engine-abi/1:mismatch\"")
file(WRITE "${_manifest}" "${_json}\n")
string(REPLACE "${_sdk}" "${WORK}/sdk-mismatch" _mismatch_args "${_consumer_args}")
execute_process(COMMAND ${_env} "${CMAKE_COMMAND}" -S "${WORK}/sdk-mismatch/share/openswmmvis-sdk/examples/engine"
    -B "${WORK}/example-mismatch" ${_mismatch_args}
    RESULT_VARIABLE _mismatch_result OUTPUT_FILE "${_logs}/mismatch-configure.log"
    ERROR_FILE "${_logs}/mismatch-configure.log")
file(READ "${_logs}/mismatch-configure.log" _mismatch_log)
if(_mismatch_result EQUAL 0 OR NOT _mismatch_log MATCHES "engine ABI")
    message(FATAL_ERROR "A mismatched engine ABI did not fail configuration. Logs: ${_logs}")
endif()

_step(model-test "${CMAKE_COMMAND}" "-DAPP=${APP}" "-DPLUGIN_DIR=${PLUGIN_DIR}"
    "-DENGINE_PLUGIN_DIR=${_module_dir}" "-DFIXTURES=${FIXTURES}"
    "-DQT_PLATFORM_PLUGINS=${QT_PLATFORM_PLUGINS}" "-DEVIDENCE=${EVIDENCE}"
    -P "${MODEL_TEST_SCRIPT}")
message(STATUS "Engine example built from the installed SDK and passed in SWMMVis. Logs: ${_logs}")
