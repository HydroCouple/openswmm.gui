# @file run_sdk_only_engine_test.cmake
# @brief Configure, build and install the SDK-only GUI against an engine package, then check
# that the installed SDK carries the engine component.
# @details A plugin repository's CI builds the SDK without the application (SWMMVIS_SDK_ONLY=ON)
# and points it at an installed engine (OPENSWMMENGINE_INSTALL_DIR). Plugins built with
# REQUIRES_ENGINE_ABI need the SDK's engine component: the engine's public headers, the engine
# ABI tag in sdk-manifest.json and, on macOS, the link stub. The tag must equal the one in the
# application build's manifest (APP_MANIFEST). Logs go to EVIDENCE/runs/<id>/.
# @author Caleb Buahin <caleb.buahin@gmail.com>
# @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.

foreach(_required SOURCE_DIR WORK EVIDENCE QT_PREFIX ENGINE_DIR APP_MANIFEST)
    if(NOT ${_required})
        message(FATAL_ERROR "run_sdk_only_engine_test.cmake needs -D${_required}")
    endif()
endforeach()
if(NOT CONFIG)
    set(CONFIG Release)
endif()
string(RANDOM LENGTH 12 ALPHABET 0123456789abcdef _run_id)
set(_logs "${EVIDENCE}/runs/${_run_id}")
file(MAKE_DIRECTORY "${_logs}")
file(WRITE "${EVIDENCE}/last-run.txt" "${_logs}\n")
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

# Only Qt and the engine package are visible to the SDK-only configure.
set(_args -G "${GENERATOR}" -DCMAKE_BUILD_TYPE=${CONFIG} -DSWMMVIS_SDK_ONLY=ON
    "-DCMAKE_PREFIX_PATH=${QT_PREFIX}" "-DOPENSWMMENGINE_INSTALL_DIR=${ENGINE_DIR}"
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF)
if(CXX_COMPILER)
    list(APPEND _args "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}")
endif()
if(OSX_ARCHITECTURES)
    list(APPEND _args "-DCMAKE_OSX_ARCHITECTURES=${OSX_ARCHITECTURES}")
endif()
set(_env "${CMAKE_COMMAND}" -E env --unset=CMAKE_PREFIX_PATH --unset=OpenSWMMEngine_DIR)
_step(configure ${_env} "${CMAKE_COMMAND}" -S "${SOURCE_DIR}" -B "${WORK}/build" ${_args})
_step(build "${CMAKE_COMMAND}" --build "${WORK}/build" --config "${CONFIG}")
_step(install "${CMAKE_COMMAND}" --install "${WORK}/build" --config "${CONFIG}"
    --component GuiSdk --prefix "${_sdk}")

file(READ "${_sdk}/lib/cmake/OpenSWMMVisSdk/sdk-manifest.json" _manifest)
file(WRITE "${_logs}/sdk-manifest.json" "${_manifest}")
string(JSON _tag GET "${_manifest}" engineAbiTag)
file(READ "${APP_MANIFEST}" _app_manifest)
string(JSON _app_tag GET "${_app_manifest}" engineAbiTag)
if(NOT _tag OR NOT _tag STREQUAL _app_tag)
    message(FATAL_ERROR "The SDK-only install's engineAbiTag is '${_tag}', the application "
        "build's is '${_app_tag}'. Logs: ${_logs}")
endif()
if(NOT EXISTS "${_sdk}/include/openswmmvis/engine/openswmm/engine/openswmm_engine.h")
    message(FATAL_ERROR "The SDK-only install has no engine headers. Logs: ${_logs}")
endif()
if(CMAKE_HOST_APPLE AND NOT EXISTS "${_sdk}/lib/openswmmvis/engine/libopenswmm.engine.tbd")
    message(FATAL_ERROR "The SDK-only install has no engine link stub. Logs: ${_logs}")
endif()
message(STATUS "The SDK-only install carries the engine component (${_tag}). Logs: ${_logs}")
