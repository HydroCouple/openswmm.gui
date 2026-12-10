# cmake/FetchSwmmvisAutomation.cmake
#
# Build SWMMVis Automation, the Python plugin, against this build's public SDK.
# It brings its own CPython runtime (swmmvis_python/, beside the module) and
# needs the external-engine openswmm wheel of this build's engine. Like the
# Data plugin it stays a loadable MODULE; the application deploys it, with its
# runtime, before platform deployment and signing.
#
# SWMMVIS_BUNDLE_PYTHON_PLUGIN: AUTO (default) bundles it when it has its wheel
# and this build's Qt is one its PySide6 is pinned for, and otherwise says why
# not; ON requires it; OFF skips it.
#
# The wheel: SWMMVIS_OPENSWMM_WHEEL names one, or, when it is empty, this file
# builds it at configure time with python/scripts/build_external_engine_wheel.py
# of the engine checkout the install came from (OPENSWMMENGINE_SOURCE_DIR, by
# default two folders above OPENSWMMENGINE_INSTALL_DIR, as in the sibling and
# CI layouts) and a Python of the runtime's version (SWMMVIS_OPENSWMM_WHEEL_PYTHON,
# by default python3.13 on PATH). Its venv, logs and wheel are in
# <build>/openswmm-wheel; the script's own CMake build is in the engine
# checkout's python/build. The wheel is built again when the engine install's
# ABI manifest, the engine's committed python/ tree, the script or the Python
# version changes; delete <build>/openswmm-wheel to rebuild it after
# uncommitted changes to the bindings.
#
# Resolution order: standard FetchContent source override, explicit checkout,
# sibling openswmm.gui.python checkout, then the pinned/configured GitHub revision.
# SPDX-License-Identifier: GPL-3.0-or-later

include_guard(GLOBAL)

set(SWMMVIS_BUNDLE_PYTHON_PLUGIN "AUTO" CACHE STRING
    "Build and package SWMMVis Automation: AUTO (when it has or can build its openswmm wheel), ON or OFF")
set_property(CACHE SWMMVIS_BUNDLE_PYTHON_PLUGIN PROPERTY STRINGS AUTO ON OFF)
set(SWMMVIS_OPENSWMM_WHEEL "" CACHE FILEPATH
    "External-engine openswmm wheel for SWMMVis Automation; empty builds it from the engine checkout")
set(OPENSWMMENGINE_SOURCE_DIR "" CACHE PATH
    "openswmm.engine checkout the engine install was built from; empty is two folders above the install")

if(NOT SWMMVIS_BUNDLE_PYTHON_PLUGIN STREQUAL "AUTO" AND NOT SWMMVIS_BUNDLE_PYTHON_PLUGIN)
    return()
endif()

# Why the plugin cannot be bundled, in one or more strings: AUTO says so and
# leaves this file, ON stops.
macro(_swmmvis_automation_unavailable)
    string(CONCAT _swmmvis_reason ${ARGV})
    if(SWMMVIS_BUNDLE_PYTHON_PLUGIN STREQUAL "AUTO")
        message(STATUS "SWMMVis Automation: not bundled (${_swmmvis_reason})")
        return()
    endif()
    message(FATAL_ERROR
        "SWMMVis Automation is bundled (SWMMVIS_BUNDLE_PYTHON_PLUGIN=${SWMMVIS_BUNDLE_PYTHON_PLUGIN}) "
        "but ${_swmmvis_reason}. Set SWMMVIS_OPENSWMM_WHEEL to a wheel, or the option to OFF.")
endmacro()

set(_swmmvis_build_wheel FALSE)
if(SWMMVIS_OPENSWMM_WHEEL)
    if(NOT EXISTS "${SWMMVIS_OPENSWMM_WHEEL}")
        message(FATAL_ERROR
            "SWMMVis Automation is bundled (SWMMVIS_BUNDLE_PYTHON_PLUGIN=${SWMMVIS_BUNDLE_PYTHON_PLUGIN}) "
            "but SWMMVIS_OPENSWMM_WHEEL names no file: '${SWMMVIS_OPENSWMM_WHEEL}'. Build it with "
            "openswmm.engine's python/scripts/build_external_engine_wheel.py, or set the option OFF.")
    endif()
else()
    set(_swmmvis_engine_source "${OPENSWMMENGINE_SOURCE_DIR}")
    if(NOT _swmmvis_engine_source AND OPENSWMMENGINE_INSTALL_DIR)
        get_filename_component(_swmmvis_engine_source "${OPENSWMMENGINE_INSTALL_DIR}/../.." ABSOLUTE)
    endif()
    set(_swmmvis_wheel_script "${_swmmvis_engine_source}/python/scripts/build_external_engine_wheel.py")
    set(_swmmvis_engine_abi "${OPENSWMMENGINE_INSTALL_DIR}/share/openswmm/engine-abi.json")
    if(NOT _swmmvis_engine_source OR NOT EXISTS "${_swmmvis_wheel_script}")
        _swmmvis_automation_unavailable("its openswmm wheel cannot be built: the engine checkout "
            "'${_swmmvis_engine_source}' has no python/scripts/build_external_engine_wheel.py")
    endif()
    if(NOT EXISTS "${_swmmvis_engine_abi}")
        _swmmvis_automation_unavailable("its openswmm wheel cannot be built: the engine install "
            "'${OPENSWMMENGINE_INSTALL_DIR}' has no share/openswmm/engine-abi.json")
    endif()
    set(_swmmvis_build_wheel TRUE)
endif()

include(FetchContent)

set(SWMMVIS_AUTOMATION_SOURCE_DIR "" CACHE PATH
    "Optional SWMMVis Automation checkout; empty selects a sibling checkout or GitHub fetch.")
set(SWMMVIS_AUTOMATION_GIT_REPOSITORY "https://github.com/HydroCouple/hydrocouple.gui.python.git" CACHE STRING
    "Git URL for SWMMVis Automation.")
set(SWMMVIS_AUTOMATION_GIT_TAG "7721f9971aefaed434f17bfa85d7d37335f9eaf7" CACHE STRING
    "Commit SHA, tag or branch of SWMMVis Automation.")

if(NOT TARGET OpenSWMMVis::Sdk OR NOT COMMAND openswmmvis_add_extension OR
   NOT EXISTS "${OpenSWMMVisSdk_MANIFEST}")
    message(FATAL_ERROR
        "The bundled SWMMVis Automation requires this GUI build's SDK target, "
        "extension helper and compatibility manifest before FetchSwmmvisAutomation is included.")
endif()

set(_swmmvis_automation_source "")
if(FETCHCONTENT_SOURCE_DIR_SWMMVISAUTOMATION)
    set(_swmmvis_automation_source "${FETCHCONTENT_SOURCE_DIR_SWMMVISAUTOMATION}")
elseif(SWMMVIS_AUTOMATION_SOURCE_DIR)
    set(_swmmvis_automation_source "${SWMMVIS_AUTOMATION_SOURCE_DIR}")
elseif(EXISTS "${CMAKE_SOURCE_DIR}/../openswmm.gui.python/CMakeLists.txt")
    set(_swmmvis_automation_source "${CMAKE_SOURCE_DIR}/../openswmm.gui.python")
endif()

# The checkout is populated first and added below, after its pins have decided
# whether this build can have it: a SOURCE_SUBDIR without a CMakeLists.txt
# makes FetchContent_MakeAvailable populate without adding the project.
if(_swmmvis_automation_source)
    if(NOT EXISTS "${_swmmvis_automation_source}/CMakeLists.txt")
        message(FATAL_ERROR
            "SWMMVis Automation checkout has no CMakeLists.txt: ${_swmmvis_automation_source}")
    endif()
    message(STATUS "openswmm.gui.python: using local checkout at ${_swmmvis_automation_source}")
    FetchContent_Declare(SwmmvisAutomation SOURCE_DIR "${_swmmvis_automation_source}"
        SOURCE_SUBDIR populate-only)
else()
    message(STATUS "openswmm.gui.python: fetching ${SWMMVIS_AUTOMATION_GIT_REPOSITORY} @ ${SWMMVIS_AUTOMATION_GIT_TAG}")
    # A full clone also supports a pinned commit outside the branch's current tip.
    FetchContent_Declare(SwmmvisAutomation
        GIT_REPOSITORY "${SWMMVIS_AUTOMATION_GIT_REPOSITORY}"
        GIT_TAG "${SWMMVIS_AUTOMATION_GIT_TAG}"
        GIT_SHALLOW FALSE
        SOURCE_SUBDIR populate-only)
endif()
FetchContent_MakeAvailable(SwmmvisAutomation)
unset(_swmmvis_automation_source)

if(_swmmvis_build_wheel)
    # The runtime's Python version and the Qt versions its PySide6 is pinned for:
    # SWMMVIS_PYSIDE6_VERSIONS, or SWMMVIS_PYSIDE6_VERSION in a checkout that pins one.
    function(_swmmvis_automation_pins pins)
        include("${pins}")
        if(DEFINED SWMMVIS_PYSIDE6_VERSIONS)
            set(_swmmvis_qt_versions "${SWMMVIS_PYSIDE6_VERSIONS}" PARENT_SCOPE)
        else()
            set(_swmmvis_qt_versions "${SWMMVIS_PYSIDE6_VERSION}" PARENT_SCOPE)
        endif()
        set(_swmmvis_python_version "${SWMMVIS_BASE_PYTHON_VERSION}" PARENT_SCOPE)
    endfunction()
    set(_swmmvis_pins "${swmmvisautomation_SOURCE_DIR}/cmake/RuntimePins.cmake")
    if(NOT EXISTS "${_swmmvis_pins}")
        _swmmvis_automation_unavailable("its checkout has no cmake/RuntimePins.cmake")
    endif()
    _swmmvis_automation_pins("${_swmmvis_pins}")
    if(NOT Qt6_VERSION IN_LIST _swmmvis_qt_versions)
        string(REPLACE ";" ", " _swmmvis_qt_list "${_swmmvis_qt_versions}")
        _swmmvis_automation_unavailable("its PySide6 is pinned for Qt ${_swmmvis_qt_list} "
            "and this build uses Qt ${Qt6_VERSION}")
    endif()

    find_program(SWMMVIS_OPENSWMM_WHEEL_PYTHON NAMES "python${_swmmvis_python_version}"
        DOC "Python ${_swmmvis_python_version} that builds the openswmm wheel for SWMMVis Automation")
    if(NOT SWMMVIS_OPENSWMM_WHEEL_PYTHON)
        _swmmvis_automation_unavailable("its openswmm wheel cannot be built: no "
            "python${_swmmvis_python_version} is on PATH (set SWMMVIS_OPENSWMM_WHEEL_PYTHON)")
    endif()
    execute_process(COMMAND "${SWMMVIS_OPENSWMM_WHEEL_PYTHON}" -c
            "import sys; print('%d.%d' % sys.version_info[:2])"
        OUTPUT_VARIABLE _swmmvis_found_version OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(NOT _swmmvis_found_version STREQUAL _swmmvis_python_version)
        _swmmvis_automation_unavailable("its openswmm wheel cannot be built: it needs Python "
            "${_swmmvis_python_version} and ${SWMMVIS_OPENSWMM_WHEEL_PYTHON} is '${_swmmvis_found_version}'")
    endif()

    set(_swmmvis_wheel_dir "${CMAKE_BINARY_DIR}/openswmm-wheel")
    file(SHA256 "${_swmmvis_engine_abi}" _swmmvis_abi_hash)
    file(SHA256 "${_swmmvis_wheel_script}" _swmmvis_script_hash)
    set(_swmmvis_python_tree "")
    find_package(Git QUIET)
    if(GIT_EXECUTABLE)
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${_swmmvis_engine_source}" rev-parse HEAD:./python
            OUTPUT_VARIABLE _swmmvis_python_tree OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET
            RESULT_VARIABLE _swmmvis_git_result)
        if(NOT _swmmvis_git_result EQUAL 0)
            set(_swmmvis_python_tree "")
        endif()
    endif()
    string(CONCAT _swmmvis_wheel_key "python ${_swmmvis_found_version}\n"
        "engine-abi.json ${_swmmvis_abi_hash}\npython/ ${_swmmvis_python_tree}\n"
        "script ${_swmmvis_script_hash}\n")
    set(_swmmvis_old_key "")
    if(EXISTS "${_swmmvis_wheel_dir}/key.txt")
        file(READ "${_swmmvis_wheel_dir}/key.txt" _swmmvis_old_key)
    endif()
    file(GLOB _swmmvis_wheels "${_swmmvis_wheel_dir}/wheelhouse/openswmm-*+abi.*.whl")
    list(LENGTH _swmmvis_wheels _swmmvis_wheel_count)
    if(NOT _swmmvis_old_key STREQUAL _swmmvis_wheel_key OR NOT _swmmvis_wheel_count EQUAL 1)
        message(STATUS "SWMMVis Automation: building the openswmm wheel from ${_swmmvis_engine_source} "
            "(logs in ${_swmmvis_wheel_dir})")
        file(REMOVE_RECURSE "${_swmmvis_wheel_dir}/wheelhouse" "${_swmmvis_wheel_dir}/key.txt")
        file(MAKE_DIRECTORY "${_swmmvis_wheel_dir}")
        if(WIN32)
            set(_swmmvis_venv_python "${_swmmvis_wheel_dir}/venv/Scripts/python.exe")
        else()
            set(_swmmvis_venv_python "${_swmmvis_wheel_dir}/venv/bin/python")
        endif()
        # The script builds without isolation, so the venv holds the engine's build requirements
        # (python/pyproject.toml), NumPy at the runtime's pin and the CMake its scikit-build
        # settings ask for. Without VCPKG_ROOT the bindings do not load the vcpkg toolchain,
        # which would install the engine's whole manifest: built against an installed engine,
        # they need only Threads, OpenMP and Python.
        foreach(_swmmvis_step IN ITEMS venv requirements wheel)
            if(_swmmvis_step STREQUAL "venv")
                set(_swmmvis_command "${SWMMVIS_OPENSWMM_WHEEL_PYTHON}" -m venv --clear
                    "${_swmmvis_wheel_dir}/venv")
            elseif(_swmmvis_step STREQUAL "requirements")
                set(_swmmvis_command "${_swmmvis_venv_python}" -m pip install --disable-pip-version-check
                    "scikit-build-core>=0.11" "cython>=3.0.12" "numpy==2.5.5" "cmake>=4.3")
            else()
                set(_swmmvis_command "${CMAKE_COMMAND}" -E env --unset=VCPKG_ROOT
                    "OPENSWMM_ENGINE_INSTALL_PREFIX=${OPENSWMMENGINE_INSTALL_DIR}"
                    "${_swmmvis_venv_python}" "${_swmmvis_wheel_script}" "${_swmmvis_wheel_dir}/wheelhouse")
            endif()
            execute_process(COMMAND ${_swmmvis_command}
                RESULT_VARIABLE _swmmvis_result
                OUTPUT_FILE "${_swmmvis_wheel_dir}/${_swmmvis_step}.log"
                ERROR_FILE "${_swmmvis_wheel_dir}/${_swmmvis_step}.log")
            if(NOT _swmmvis_result EQUAL 0)
                message(FATAL_ERROR "SWMMVis Automation: building the openswmm wheel failed at its "
                    "${_swmmvis_step} step (${_swmmvis_result}); see ${_swmmvis_wheel_dir}/${_swmmvis_step}.log")
            endif()
        endforeach()
        file(GLOB _swmmvis_wheels "${_swmmvis_wheel_dir}/wheelhouse/openswmm-*+abi.*.whl")
        list(LENGTH _swmmvis_wheels _swmmvis_wheel_count)
        if(NOT _swmmvis_wheel_count EQUAL 1)
            message(FATAL_ERROR "SWMMVis Automation: the openswmm wheel build left ${_swmmvis_wheel_count} "
                "stamped wheels in ${_swmmvis_wheel_dir}/wheelhouse; see ${_swmmvis_wheel_dir}/wheel.log")
        endif()
        file(WRITE "${_swmmvis_wheel_dir}/key.txt" "${_swmmvis_wheel_key}")
    endif()
    # A normal variable: the cache entry stays empty, so the next configure checks the key again.
    set(SWMMVIS_OPENSWMM_WHEEL "${_swmmvis_wheels}")
    message(STATUS "SWMMVis Automation: openswmm wheel ${SWMMVIS_OPENSWMM_WHEEL}")
    set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${_swmmvis_engine_abi}")
endif()

add_subdirectory("${swmmvisautomation_SOURCE_DIR}" "${swmmvisautomation_BINARY_DIR}")

if(NOT TARGET swmmvis_python)
    message(FATAL_ERROR
        "The selected SWMMVis Automation checkout did not define the swmmvis_python plugin target.")
endif()
