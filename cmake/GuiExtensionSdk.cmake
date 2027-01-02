# Copyright (c) 2026 Caleb Buahin. All rights reserved.
# SPDX-License-Identifier: GPL-3.0-or-later
include(CMakePackageConfigHelpers)

set(OPENSWMMVIS_SDK_API_VERSION "1.15")
set(_sdk_engine_tag "")
set(_sdk_engine_header_root "")
if(TARGET OpenSWMMEngine::openswmm_engine)
    get_target_property(_sdk_engine_includes OpenSWMMEngine::openswmm_engine INTERFACE_INCLUDE_DIRECTORIES)
    foreach(_directory IN LISTS _sdk_engine_includes)
        if(EXISTS "${_directory}/openswmm/engine/openswmm_engine.h")
            set(_sdk_engine_header_root "${_directory}")
            if(EXISTS "${_directory}/openswmm/engine/openswmm_abi_tag.h")
                set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                    "${_directory}/openswmm/engine/openswmm_abi_tag.h")
                file(STRINGS "${_directory}/openswmm/engine/openswmm_abi_tag.h" _sdk_tag_definition
                    REGEX "^#define OPENSWMM_ENGINE_ABI_TAG ")
                string(REGEX MATCH "\"([^\"]+)\"" _sdk_tag_match "${_sdk_tag_definition}")
                if(_sdk_tag_match)
                    set(_sdk_engine_tag "${CMAKE_MATCH_1}")
                    break()
                endif()
            endif()
            file(GLOB _sdk_engine_headers CONFIGURE_DEPENDS "${_directory}/openswmm/engine/*.h")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_sdk_engine_headers})
            list(SORT _sdk_engine_headers)
            set(_sdk_hashes "")
            foreach(_header IN LISTS _sdk_engine_headers)
                file(SHA256 "${_header}" _hash)
                string(APPEND _sdk_hashes "${_hash}")
            endforeach()
            string(SHA256 _sdk_engine_tag "${_sdk_hashes}")
            set(_sdk_engine_tag "headers-sha256:${_sdk_engine_tag}")
            break()
        endif()
    endforeach()
endif()
string(REGEX MATCH "^[0-9]+" _sdk_compiler_major "${CMAKE_CXX_COMPILER_VERSION}")
set(_sdk_compiler_abi "${CMAKE_CXX_COMPILER_ID}-${_sdk_compiler_major}-${CMAKE_SIZEOF_VOID_P}")
if(MSVC)
    set(_sdk_compiler_abi "msvc-${MSVC_TOOLSET_VERSION}-${CMAKE_SIZEOF_VOID_P}")
endif()
if(APPLE AND CMAKE_OSX_ARCHITECTURES)
    string(REPLACE ";" "+" _sdk_arch "${CMAKE_OSX_ARCHITECTURES}")
else()
    set(_sdk_arch "${CMAKE_SYSTEM_PROCESSOR}")
endif()
set(_sdk_manifest "{\"guiVersion\":\"${PROJECT_VERSION}\",\"sdkApiVersion\":\"${OPENSWMMVIS_SDK_API_VERSION}\",\"qt\":\"${Qt6_VERSION}\",\"compilerAbi\":\"${_sdk_compiler_abi}\",\"engineVersion\":\"${PROJECT_VERSION}\",\"engineAbiTag\":\"${_sdk_engine_tag}\",\"arch\":\"${_sdk_arch}\"}")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/sdk")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/sdk/sdk-manifest.json" "${_sdk_manifest}\n")
set(OpenSWMMVisSdk_MANIFEST "${CMAKE_CURRENT_BINARY_DIR}/sdk/sdk-manifest.json")
include("${CMAKE_CURRENT_LIST_DIR}/OpenSWMMVisExtension.cmake")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/sdk/sdk-build-manifest.h"
    "#pragma once\n#define OPENSWMMVIS_SDK_MANIFEST_JSON R\"manifest(${_sdk_manifest})manifest\"\n")

add_library(openswmmvis_sdk INTERFACE)
add_library(OpenSWMMVis::Sdk ALIAS openswmmvis_sdk)
set_target_properties(openswmmvis_sdk PROPERTIES EXPORT_NAME Sdk)
target_compile_features(openswmmvis_sdk INTERFACE cxx_std_20)
target_include_directories(openswmmvis_sdk INTERFACE
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/openswmmvis>)
target_link_libraries(openswmmvis_sdk INTERFACE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network)

install(TARGETS openswmmvis_sdk EXPORT OpenSWMMVisSdkTargets COMPONENT GuiSdk)

# Engine component: the engine's public C headers and OpenSWMMVis::Engine. The target names the
# engine library only, so a plugin binds to the engine image the host has already loaded. The SDK
# carries a link stub where the platform linker needs one, never the engine library itself:
# macOS a text stub (.tbd) with the engine's @rpath install name; Windows the import library;
# Linux nothing, because a module may leave the engine's symbols to the host at load time.
if(_sdk_engine_header_root)
    install(DIRECTORY "${_sdk_engine_header_root}/openswmm/engine/"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/openswmmvis/engine/openswmm/engine"
        COMPONENT GuiSdk FILES_MATCHING PATTERN "*.h")
    set(_sdk_engine_stub "")
    if(APPLE)
        execute_process(COMMAND xcrun --find tapi OUTPUT_VARIABLE _sdk_tapi
            OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE _sdk_tapi_result)
        if(_sdk_tapi_result EQUAL 0 AND EXISTS "${_sdk_tapi}")
            set(_sdk_engine_stub "${CMAKE_CURRENT_BINARY_DIR}/sdk/engine/libopenswmm.engine.tbd")
            add_custom_command(OUTPUT "${_sdk_engine_stub}"
                COMMAND "${_sdk_tapi}" stubify "$<TARGET_FILE:OpenSWMMEngine::openswmm_engine>"
                    -o "${_sdk_engine_stub}"
                DEPENDS "$<TARGET_FILE:OpenSWMMEngine::openswmm_engine>"
                COMMENT "Writing the SDK engine link stub" VERBATIM)
            add_custom_target(openswmmvis_sdk_engine_stub ALL DEPENDS "${_sdk_engine_stub}")
        else()
            message(WARNING "xcrun cannot find tapi; the installed SDK will have no engine link "
                "stub, and plugins built against it with REQUIRES_ENGINE_ABI will not link.")
        endif()
    elseif(WIN32)
        get_target_property(_sdk_engine_configs OpenSWMMEngine::openswmm_engine
            IMPORTED_CONFIGURATIONS)
        get_target_property(_sdk_engine_implib OpenSWMMEngine::openswmm_engine IMPORTED_IMPLIB)
        foreach(_config IN LISTS _sdk_engine_configs ITEMS RELEASE RELWITHDEBINFO MINSIZEREL)
            if(_sdk_engine_implib)
                break()
            endif()
            get_target_property(_sdk_engine_implib OpenSWMMEngine::openswmm_engine
                IMPORTED_IMPLIB_${_config})
        endforeach()
        if(_sdk_engine_implib)
            set(_sdk_engine_stub "${_sdk_engine_implib}")
        endif()
    endif()
    add_library(openswmmvis_engine INTERFACE)
    add_library(OpenSWMMVis::Engine ALIAS openswmmvis_engine)
    set_target_properties(openswmmvis_engine PROPERTIES EXPORT_NAME Engine)
    target_include_directories(openswmmvis_engine INTERFACE
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/openswmmvis/engine>)
    target_link_libraries(openswmmvis_engine INTERFACE
        $<BUILD_INTERFACE:OpenSWMMEngine::openswmm_engine>)
    if(_sdk_engine_stub)
        get_filename_component(_sdk_engine_stub_name "${_sdk_engine_stub}" NAME)
        install(FILES "${_sdk_engine_stub}" DESTINATION "${CMAKE_INSTALL_LIBDIR}/openswmmvis/engine"
            COMPONENT GuiSdk)
        set(_sdk_engine_stub_path "${CMAKE_INSTALL_LIBDIR}/openswmmvis/engine/${_sdk_engine_stub_name}")
        target_link_libraries(openswmmvis_engine INTERFACE
            "$<INSTALL_INTERFACE:$<INSTALL_PREFIX>/${_sdk_engine_stub_path}>")
    endif()
    install(TARGETS openswmmvis_engine EXPORT OpenSWMMVisSdkTargets COMPONENT GuiSdk)
    set(OpenSWMMVisSdk_ENGINE_ABI_HEADER
        "${_sdk_engine_header_root}/openswmm/engine/openswmm_abi_tag.h")
    install(DIRECTORY "${PROJECT_SOURCE_DIR}/examples/extensions/engine/"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/examples/engine" COMPONENT GuiSdk)
endif()
install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/sdk/"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/openswmmvis/sdk" COMPONENT GuiSdk)
install(FILES "${PROJECT_SOURCE_DIR}/docs/sdk/extensions.dox"
    "${PROJECT_SOURCE_DIR}/docs/manual/26_extensions.md"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/openswmmvis-sdk" COMPONENT GuiSdk)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/examples/extensions/template/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/examples/template" COMPONENT GuiSdk)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/examples/extensions/events/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/examples/events" COMPONENT GuiSdk)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/examples/extensions/lifecycle/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/examples/lifecycle" COMPONENT GuiSdk)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/examples/extensions/views/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/examples/views" COMPONENT GuiSdk)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/examples/extensions/activity/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/examples/activity" COMPONENT GuiSdk)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/examples/extensions/values/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/examples/values" COMPONENT GuiSdk)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/examples/extensions/toolbox/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/examples/toolbox" COMPONENT GuiSdk)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/examples/extensions/runs/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/examples/runs" COMPONENT GuiSdk)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/examples/extensions/results/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/examples/results" COMPONENT GuiSdk)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/examples/extensions/process/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/examples/process" COMPONENT GuiSdk)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/examples/extensions/participants/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/examples/participants" COMPONENT GuiSdk)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/examples/extensions/modelfiles/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/examples/modelfiles" COMPONENT GuiSdk)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/examples/extensions/statusbar/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/examples/statusbar" COMPONENT GuiSdk)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/examples/extensions/ai/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/examples/ai" COMPONENT GuiSdk)
install(PROGRAMS "${PROJECT_SOURCE_DIR}/packaging/sdk/component_package.py"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/tools" COMPONENT GuiSdk)
set(OpenSWMMVisSdk_ACTIVITY_ADAPTER_SOURCE "${PROJECT_SOURCE_DIR}/src/sdk/ActivitySignalAdapter.cpp")
set(OpenSWMMVisSdk_ACTIVITY_ADAPTER_HEADER "${PROJECT_SOURCE_DIR}/include/sdk/qt/ActivitySignalAdapter.hpp")
install(FILES "${OpenSWMMVisSdk_ACTIVITY_ADAPTER_SOURCE}"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/qt" COMPONENT GuiSdk)
set(OpenSWMMVisSdk_VIEW_ADAPTER_SOURCE "${PROJECT_SOURCE_DIR}/src/sdk/ViewSignalAdapter.cpp")
set(OpenSWMMVisSdk_VIEW_ADAPTER_HEADER "${PROJECT_SOURCE_DIR}/include/sdk/qt/ViewSignalAdapter.hpp")
install(FILES "${OpenSWMMVisSdk_VIEW_ADAPTER_SOURCE}"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/qt" COMPONENT GuiSdk)
set(OpenSWMMVisSdk_EVENT_ADAPTER_SOURCE "${PROJECT_SOURCE_DIR}/src/sdk/EventSignalAdapter.cpp")
set(OpenSWMMVisSdk_EVENT_ADAPTER_HEADER
    "${PROJECT_SOURCE_DIR}/include/sdk/qt/EventSignalAdapter.hpp")
install(FILES "${OpenSWMMVisSdk_EVENT_ADAPTER_SOURCE}"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/openswmmvis-sdk/qt" COMPONENT GuiSdk)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/sdk/sdk-manifest.json"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/OpenSWMMVisSdk" COMPONENT GuiSdk)
install(EXPORT OpenSWMMVisSdkTargets NAMESPACE OpenSWMMVis::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/OpenSWMMVisSdk" COMPONENT GuiSdk)
configure_package_config_file("${PROJECT_SOURCE_DIR}/cmake/OpenSWMMVisSdkConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/sdk/OpenSWMMVisSdkConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/OpenSWMMVisSdk"
    PATH_VARS CMAKE_INSTALL_DATADIR CMAKE_INSTALL_INCLUDEDIR)
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/sdk/OpenSWMMVisSdkConfigVersion.cmake"
    VERSION "${OPENSWMMVIS_SDK_API_VERSION}" COMPATIBILITY SameMajorVersion)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/sdk/OpenSWMMVisSdkConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/sdk/OpenSWMMVisSdkConfigVersion.cmake"
    "${PROJECT_SOURCE_DIR}/cmake/OpenSWMMVisExtension.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/OpenSWMMVisSdk" COMPONENT GuiSdk)

if(NOT SWMMVIS_SDK_ONLY)
    add_library(openswmmvis_extensions STATIC
        "${PROJECT_SOURCE_DIR}/include/plugins/extensionmanager.h"
        "${PROJECT_SOURCE_DIR}/include/plugins/guiextensionhost.h"
        "${PROJECT_SOURCE_DIR}/include/plugins/extensionactivityui.h"
        "${PROJECT_SOURCE_DIR}/src/plugins/extensionactivityui.cpp"
        "${PROJECT_SOURCE_DIR}/include/plugins/extensionstateregistry.h"
        "${PROJECT_SOURCE_DIR}/src/plugins/extensionmanager.cpp"
        "${PROJECT_SOURCE_DIR}/src/plugins/extensionnetwork.cpp"
        "${PROJECT_SOURCE_DIR}/include/plugins/useraiconnections.h"
        "${PROJECT_SOURCE_DIR}/src/plugins/useraiconnections.cpp"
        "${PROJECT_SOURCE_DIR}/include/plugins/registrycatalog.h"
        "${PROJECT_SOURCE_DIR}/src/plugins/registrycatalog.cpp"
        "${PROJECT_SOURCE_DIR}/include/plugins/registrycatalogmodel.h"
        "${PROJECT_SOURCE_DIR}/src/plugins/registrycatalogmodel.cpp"
        "${PROJECT_SOURCE_DIR}/include/plugins/registryservice.h"
        "${PROJECT_SOURCE_DIR}/src/plugins/registryservice.cpp"
        "${PROJECT_SOURCE_DIR}/include/plugins/registrysignature.h"
        "${PROJECT_SOURCE_DIR}/src/plugins/registrysignature.cpp"
        "${PROJECT_SOURCE_DIR}/include/plugins/componentstore.h"
        "${PROJECT_SOURCE_DIR}/src/plugins/componentstore.cpp"
        "${PROJECT_SOURCE_DIR}/include/plugins/registryinstaller.h"
        "${PROJECT_SOURCE_DIR}/src/plugins/registryinstaller.cpp"
        "${PROJECT_SOURCE_DIR}/include/plugins/installedcomponents.h"
        "${PROJECT_SOURCE_DIR}/src/plugins/installedcomponents.cpp"
        "${PROJECT_SOURCE_DIR}/include/plugins/strictzip.h"
        "${PROJECT_SOURCE_DIR}/src/plugins/strictzip.cpp"
        "${PROJECT_SOURCE_DIR}/src/plugins/extensionattributes.cpp"
        "${PROJECT_SOURCE_DIR}/src/plugins/extensionevents.cpp"
        "${PROJECT_SOURCE_DIR}/src/plugins/extensionstateregistry.cpp"
        "${PROJECT_SOURCE_DIR}/src/plugins/guiextensionhost.cpp"
        "${PROJECT_SOURCE_DIR}/include/plugins/agenttoolregistry.h"
        "${PROJECT_SOURCE_DIR}/src/plugins/agenttoolregistry.cpp"
        "${PROJECT_SOURCE_DIR}/include/plugins/extensiontoolbox.h"
        "${PROJECT_SOURCE_DIR}/src/plugins/extensiontoolbox.cpp"
        "${PROJECT_SOURCE_DIR}/src/plugins/extensiontoolservices.cpp"
        "${PROJECT_SOURCE_DIR}/include/plugins/extensiontoolruns.h"
        "${PROJECT_SOURCE_DIR}/src/plugins/extensiontoolruns.cpp"
        "${PROJECT_SOURCE_DIR}/include/ui/panels/toolboxpanel.h"
        "${PROJECT_SOURCE_DIR}/src/ui/panels/toolboxpanel.cpp"
        "${PROJECT_SOURCE_DIR}/include/ui/panels/toolrunspanel.h"
        "${PROJECT_SOURCE_DIR}/src/ui/panels/toolrunspanel.cpp")
    set_target_properties(openswmmvis_extensions PROPERTIES AUTOMOC ON)
    target_include_directories(openswmmvis_extensions PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/sdk")
    target_link_libraries(openswmmvis_extensions PUBLIC openswmmvis_sdk openswmmvis_ai)
    # The plugin catalogue's signature is an Ed25519 signature, checked with OpenSSL.
    find_package(OpenSSL REQUIRED)
    target_link_libraries(openswmmvis_extensions PRIVATE OpenSSL::Crypto)
    # A downloaded plugin archive is inflated with zlib (strictzip.cpp).
    find_package(ZLIB REQUIRED)
    target_link_libraries(openswmmvis_extensions PRIVATE ZLIB::ZLIB)
endif()
