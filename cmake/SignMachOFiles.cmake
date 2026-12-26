# cmake/SignMachOFiles.cmake
#
# Script mode: cmake -DFOLDER=<folder> -DIDENTITY=<identity> [-DOPTIONS=<codesign options>]
#                    [-DENTITLEMENTS=<plist>] -P cmake/SignMachOFiles.cmake
#
# Signs every Mach-O file under FOLDER one by one. The bundle's own
# `codesign --deep` signs only code in code locations; files under
# Contents/Resources are sealed by hash, so the Mach-O files there (SWMMVis
# Automation's Python runtime) must be signed before the bundle is.
# OPTIONS is a space-separated string, such as "--options runtime --timestamp"
# for a real identity. ENTITLEMENTS, when given, is applied to the Mach-O
# executables (the runtime's python3, ruff), not to its libraries.
# Symbolic links are skipped; their targets are signed. With OPTIONS, the Mach-O
# files inside wheels are signed too (sign_wheels.py).
# SPDX-License-Identifier: GPL-3.0-or-later

if(NOT IS_DIRECTORY "${FOLDER}")
    message(FATAL_ERROR "SignMachOFiles: no folder ${FOLDER}")
endif()
separate_arguments(_options UNIX_COMMAND "${OPTIONS}")
file(GLOB_RECURSE _files LIST_DIRECTORIES false "${FOLDER}/*")
list(FILTER _files EXCLUDE REGEX "(/__pycache__/|\\.(py|pyi|pyc|txt|json|h|whl)$)")
set(_signed 0)
foreach(_file IN LISTS _files)
    if(IS_SYMLINK "${_file}")
        continue()
    endif()
    file(READ "${_file}" _magic LIMIT 4 HEX)
    if(NOT _magic MATCHES "^(cffaedfe|feedfacf|cefaedfe|feedface|cafebabe)$")
        continue()
    endif()
    set(_entitlements)
    if(ENTITLEMENTS)
        execute_process(COMMAND file -b "${_file}" OUTPUT_VARIABLE _kind)
        if(_kind MATCHES "executable")
            set(_entitlements --entitlements "${ENTITLEMENTS}")
        endif()
    endif()
    execute_process(COMMAND codesign --force --sign "${IDENTITY}" ${_options} ${_entitlements} "${_file}"
        RESULT_VARIABLE _result ERROR_VARIABLE _error)
    if(NOT _result EQUAL 0)
        message(FATAL_ERROR "codesign failed on ${_file}: ${_error}")
    endif()
    math(EXPR _signed "${_signed} + 1")
endforeach()
# Only a notarized app needs its wheels signed inside (OPTIONS is empty for ad-hoc signing).
if(_options)
    find_program(_python NAMES python3 REQUIRED)
    execute_process(COMMAND "${_python}" "${CMAKE_CURRENT_LIST_DIR}/sign_wheels.py"
            "${FOLDER}" "${IDENTITY}" ${_options}
        COMMAND_ERROR_IS_FATAL ANY)
endif()
message(STATUS "SignMachOFiles: signed ${_signed} Mach-O files in ${FOLDER} (identity=${IDENTITY})")
