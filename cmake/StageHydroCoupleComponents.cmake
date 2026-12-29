# SPDX-License-Identifier: GPL-3.0-or-later
#
# Script: copy the engine's HydroCouple components, and every library of the engine package they
# load, into one folder that works by itself. The folder is handed to HydroCouple Composer, a
# separate program. It holds its own copy of the engine library because the engine, when it
# starts, loads every library beside itself: beside the application's own copy that would be
# SWMMVis's Qt libraries, inside Composer's process.
#
#   cmake -DENGINE_PREFIX=<engine install tree> -DDEST=<folder> -P StageHydroCoupleComponents.cmake
#
# The content is the engine's own component archive (cmake/PackageHydroCoupleComponent.cmake in
# openswmm.engine), with the manifest under its installed name.

foreach(_required ENGINE_PREFIX DEST)
    if(NOT DEFINED ${_required})
        message(FATAL_ERROR "StageHydroCoupleComponents.cmake needs -D${_required}=...")
    endif()
endforeach()

set(_components "${ENGINE_PREFIX}/lib/hydrocouple/components")
file(GLOB _beside "${_components}/*")
set(_modules ${_beside})
list(FILTER _modules INCLUDE REGEX "\\.(so|dylib|dll)$")
if(NOT _modules)
    message(FATAL_ERROR "${_components} holds no component library. "
        "Was the engine built with OPENSWMM_WITH_HYDROCOUPLE=ON?")
endif()

file(REMOVE_RECURSE "${DEST}")
file(MAKE_DIRECTORY "${DEST}")
file(COPY ${_beside} DESTINATION "${DEST}")

if(POLICY CMP0207)
    cmake_policy(SET CMP0207 NEW)
endif()
file(GET_RUNTIME_DEPENDENCIES
    MODULES ${_modules}
    RESOLVED_DEPENDENCIES_VAR _resolved
    UNRESOLVED_DEPENDENCIES_VAR _unresolved
    CONFLICTING_DEPENDENCIES_PREFIX _conflicting
    PRE_EXCLUDE_REGEXES "^ld-linux"
    DIRECTORIES "${ENGINE_PREFIX}/bin" "${ENGINE_PREFIX}/lib" "${ENGINE_PREFIX}/lib64")
set(_engine FALSE)
foreach(_path IN LISTS _resolved _unresolved _conflicting_FILENAMES)
    get_filename_component(_name "${_path}" NAME)
    foreach(_folder bin lib lib64)
        if(EXISTS "${ENGINE_PREFIX}/${_folder}/${_name}" AND NOT EXISTS "${DEST}/${_name}")
            # The name the components ask for, with the file's content: no links.
            file(REAL_PATH "${ENGINE_PREFIX}/${_folder}/${_name}" _real)
            file(COPY_FILE "${_real}" "${DEST}/${_name}")
            if(_name MATCHES "openswmm\\.engine")
                set(_engine TRUE)
            endif()
        endif()
    endforeach()
endforeach()
if(NOT _engine)
    message(FATAL_ERROR "The engine library was not found among the components' dependencies.")
endif()

# The engine's build stamp, and the license text of what is compiled into the components.
file(COPY "${ENGINE_PREFIX}/share/openswmm/engine-abi.json"
          "${ENGINE_PREFIX}/share/openswmm/LICENSE"
          "${ENGINE_PREFIX}/share/openswmm/NOTICE"
     DESTINATION "${DEST}")

# As for the application's own engine library: without the build machine's Homebrew folders,
# the engine finds the OpenMP library beside it.
if(CMAKE_HOST_APPLE)
    file(GLOB _copies "${DEST}/*.dylib" "${DEST}/*.so")
    foreach(_copy IN LISTS _copies)
        foreach(_rpath /opt/homebrew/opt/libomp/lib /usr/local/opt/libomp/lib)
            execute_process(COMMAND install_name_tool -delete_rpath "${_rpath}" "${_copy}"
                OUTPUT_QUIET ERROR_QUIET)
        endforeach()
    endforeach()
endif()

file(GLOB _files RELATIVE "${DEST}" "${DEST}/*")
list(SORT _files)
list(JOIN _files " " _listing)
message(STATUS "HydroCouple components staged in ${DEST}: ${_listing}")
