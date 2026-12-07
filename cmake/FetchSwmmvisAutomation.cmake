# cmake/FetchSwmmvisAutomation.cmake
#
# Build SWMMVis Automation, the Python plugin, against this build's public SDK.
# It brings its own CPython runtime (swmmvis_python/, beside the module) and
# needs the external-engine openswmm wheel of this build's engine
# (python/scripts/build_external_engine_wheel.py in openswmm.engine). Like the
# Data plugin it stays a loadable MODULE; the application deploys it, with its
# runtime, before platform deployment and signing.
#
# SWMMVIS_BUNDLE_PYTHON_PLUGIN: AUTO (default) bundles it when
# SWMMVIS_OPENSWMM_WHEEL names the wheel, ON requires the wheel, OFF skips it.
#
# Resolution order: standard FetchContent source override, explicit checkout,
# sibling openswmm.gui.python checkout, then the pinned/configured GitHub revision.
# SPDX-License-Identifier: GPL-3.0-or-later

include_guard(GLOBAL)

set(SWMMVIS_BUNDLE_PYTHON_PLUGIN "AUTO" CACHE STRING
    "Build and package SWMMVis Automation: AUTO (when SWMMVIS_OPENSWMM_WHEEL is set), ON or OFF")
set_property(CACHE SWMMVIS_BUNDLE_PYTHON_PLUGIN PROPERTY STRINGS AUTO ON OFF)
set(SWMMVIS_OPENSWMM_WHEEL "" CACHE FILEPATH
    "External-engine openswmm wheel built from this build's engine, for SWMMVis Automation")

if(SWMMVIS_BUNDLE_PYTHON_PLUGIN STREQUAL "AUTO")
    if(NOT SWMMVIS_OPENSWMM_WHEEL)
        message(STATUS "SWMMVis Automation: not bundled (SWMMVIS_OPENSWMM_WHEEL is not set)")
        return()
    endif()
elseif(NOT SWMMVIS_BUNDLE_PYTHON_PLUGIN)
    return()
endif()
if(NOT EXISTS "${SWMMVIS_OPENSWMM_WHEEL}")
    message(FATAL_ERROR
        "SWMMVis Automation is bundled (SWMMVIS_BUNDLE_PYTHON_PLUGIN=${SWMMVIS_BUNDLE_PYTHON_PLUGIN}) "
        "but SWMMVIS_OPENSWMM_WHEEL names no file: '${SWMMVIS_OPENSWMM_WHEEL}'. Build it with "
        "openswmm.engine's python/scripts/build_external_engine_wheel.py, or set the option OFF.")
endif()

include(FetchContent)

set(SWMMVIS_AUTOMATION_SOURCE_DIR "" CACHE PATH
    "Optional SWMMVis Automation checkout; empty selects a sibling checkout or GitHub fetch.")
set(SWMMVIS_AUTOMATION_GIT_REPOSITORY "https://github.com/HydroCouple/hydrocouple.gui.python.git" CACHE STRING
    "Git URL for SWMMVis Automation.")
set(SWMMVIS_AUTOMATION_GIT_TAG "123937ee0758f557a97e5dec95982faf15f7dd3e" CACHE STRING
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

if(_swmmvis_automation_source)
    if(NOT EXISTS "${_swmmvis_automation_source}/CMakeLists.txt")
        message(FATAL_ERROR
            "SWMMVis Automation checkout has no CMakeLists.txt: ${_swmmvis_automation_source}")
    endif()
    message(STATUS "openswmm.gui.python: using local checkout at ${_swmmvis_automation_source}")
    FetchContent_Declare(SwmmvisAutomation SOURCE_DIR "${_swmmvis_automation_source}")
else()
    message(STATUS "openswmm.gui.python: fetching ${SWMMVIS_AUTOMATION_GIT_REPOSITORY} @ ${SWMMVIS_AUTOMATION_GIT_TAG}")
    # A full clone also supports a pinned commit outside the branch's current tip.
    FetchContent_Declare(SwmmvisAutomation
        GIT_REPOSITORY "${SWMMVIS_AUTOMATION_GIT_REPOSITORY}"
        GIT_TAG "${SWMMVIS_AUTOMATION_GIT_TAG}"
        GIT_SHALLOW FALSE)
endif()

FetchContent_MakeAvailable(SwmmvisAutomation)

if(NOT TARGET swmmvis_python)
    message(FATAL_ERROR
        "The selected SWMMVis Automation checkout did not define the swmmvis_python plugin target.")
endif()
unset(_swmmvis_automation_source)
