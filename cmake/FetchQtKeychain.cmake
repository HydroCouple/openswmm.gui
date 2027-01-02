# cmake/FetchQtKeychain.cmake
#
# Provides the qt6keychain target: macOS Keychain, Windows Credential Manager, and the Secret
# Service or KWallet on Linux. Built from source as a static library, because the vcpkg port
# depends on vcpkg's own qtbase and would build a second Qt.
#
# Linux needs libsecret's headers (libsecret-1-dev). They are required rather than optional: a
# build without them would quietly be unable to keep keys on most Linux desktops.
include_guard(GLOBAL)
include(FetchContent)
# In a function, so the library's options do not reach the rest of the build.
function(_openswmmvis_fetch_qtkeychain)
    set(BUILD_WITH_QT6 ON)
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_TRANSLATIONS OFF)
    set(BUILD_TEST_APPLICATION OFF)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    set(_exclude "")
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.28)
        set(_exclude EXCLUDE_FROM_ALL)
    endif()
    FetchContent_Declare(qtkeychain
        GIT_REPOSITORY https://github.com/frankosterfeld/qtkeychain.git
        GIT_TAG 38ff50766c7e4ec490fecb2d9939b7cdc4b74b8e # 0.14.3
        ${_exclude})
    FetchContent_MakeAvailable(qtkeychain)
    target_include_directories(qt6keychain SYSTEM INTERFACE
        "$<BUILD_INTERFACE:${qtkeychain_SOURCE_DIR}>" "$<BUILD_INTERFACE:${qtkeychain_BINARY_DIR}>")
    target_compile_definitions(qt6keychain PUBLIC QT6KEYCHAIN_STATIC_DEFINE)
    # Its license file names no copyright holder; the sources do.
    file(READ "${qtkeychain_SOURCE_DIR}/COPYING" _license)
    file(WRITE "${qtkeychain_BINARY_DIR}/LICENSE.txt"
        "QtKeychain 0.14.3\n"
        "Copyright (C) 2011-2015 Frank Osterfeld\nCopyright (C) 2016 Mathias Hasselmann\n${_license}")
    install(FILES "${qtkeychain_BINARY_DIR}/LICENSE.txt"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/QtKeychain")
endfunction()
_openswmmvis_fetch_qtkeychain()
