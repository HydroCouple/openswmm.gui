# cmake/FetchOpenSWMMMentor.cmake
#
# Build the OpenSWMM Mentor GUI extension against this build's public SDK. Like
# the Data plugin it stays a loadable MODULE, and the application deploys it
# before platform deployment and signing. Its catalogue is compiled into the
# module, so the module and its LICENSE are all that is packaged.
#
# SWMMVIS_BUNDLE_MENTOR_PLUGIN is OFF by default: the Mentor repository is not
# yet public, so a build without access to it could not fetch it.
#
# Resolution order: standard FetchContent source override, explicit checkout,
# sibling openswmm-mentor checkout, then the pinned/configured GitHub revision.
# SPDX-License-Identifier: GPL-3.0-or-later

include_guard(GLOBAL)

option(SWMMVIS_BUNDLE_MENTOR_PLUGIN "Build and package the OpenSWMM Mentor GUI extension" OFF)
if(NOT SWMMVIS_BUNDLE_MENTOR_PLUGIN)
    return()
endif()

include(FetchContent)

set(OPENSWMM_MENTOR_SOURCE_DIR "" CACHE PATH
    "Optional OpenSWMM Mentor checkout; empty selects a sibling checkout or GitHub fetch.")
set(OPENSWMM_MENTOR_GIT_REPOSITORY "https://github.com/HydroCouple/openswmm-mentor.git" CACHE STRING
    "Git URL for the OpenSWMM Mentor GUI extension.")
set(OPENSWMM_MENTOR_GIT_TAG "706a2484079c1853fee084d73d2e6d4fb0b44297" CACHE STRING
    "Commit SHA, tag or branch of the OpenSWMM Mentor GUI extension.")

if(NOT TARGET OpenSWMMVis::Sdk OR NOT COMMAND openswmmvis_add_extension OR
   NOT EXISTS "${OpenSWMMVisSdk_MANIFEST}")
    message(FATAL_ERROR
        "The bundled OpenSWMM Mentor requires this GUI build's SDK target, "
        "extension helper and compatibility manifest before FetchOpenSWMMMentor is included.")
endif()

set(_openswmm_mentor_source "")
if(FETCHCONTENT_SOURCE_DIR_OPENSWMMMENTOR)
    set(_openswmm_mentor_source "${FETCHCONTENT_SOURCE_DIR_OPENSWMMMENTOR}")
elseif(OPENSWMM_MENTOR_SOURCE_DIR)
    set(_openswmm_mentor_source "${OPENSWMM_MENTOR_SOURCE_DIR}")
elseif(EXISTS "${CMAKE_SOURCE_DIR}/../openswmm-mentor/CMakeLists.txt")
    set(_openswmm_mentor_source "${CMAKE_SOURCE_DIR}/../openswmm-mentor")
endif()

if(_openswmm_mentor_source)
    if(NOT EXISTS "${_openswmm_mentor_source}/CMakeLists.txt")
        message(FATAL_ERROR
            "OpenSWMM Mentor checkout has no CMakeLists.txt: ${_openswmm_mentor_source}")
    endif()
    message(STATUS "openswmm-mentor: using local checkout at ${_openswmm_mentor_source}")
    FetchContent_Declare(OpenSWMMMentor SOURCE_DIR "${_openswmm_mentor_source}")
else()
    message(STATUS "openswmm-mentor: fetching ${OPENSWMM_MENTOR_GIT_REPOSITORY} @ ${OPENSWMM_MENTOR_GIT_TAG}")
    # A full clone also supports a pinned commit outside the branch's current tip.
    FetchContent_Declare(OpenSWMMMentor
        GIT_REPOSITORY "${OPENSWMM_MENTOR_GIT_REPOSITORY}"
        GIT_TAG "${OPENSWMM_MENTOR_GIT_TAG}"
        GIT_SHALLOW FALSE)
endif()

FetchContent_MakeAvailable(OpenSWMMMentor)

if(NOT TARGET openswmm_mentor)
    message(FATAL_ERROR
        "The selected OpenSWMM Mentor checkout did not define the openswmm_mentor plugin target.")
endif()
unset(_openswmm_mentor_source)
