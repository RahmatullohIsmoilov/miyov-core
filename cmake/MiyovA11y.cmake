# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# AccessKit (accesskit-c 0.24.0, MIT OR Apache-2.0) for miyov-a11y: exposes
# the miyov accessibility tree to Windows UI Automation and Linux AT-SPI.
#
# MiyovUI uses accesskit-c 0.24.0 with the patches in third_party/accesskit
# (menu access keys and shortcuts, table row and column counts, for
# Narrator and Orca). .github/workflows/accesskit.yml builds it and
# publishes the static libraries as a release asset of this repository, in
# accesskit-c's own archive layout, so no Rust toolchain is needed here. It
# is downloaded once per build tree, pinned by SHA-256. Offline builds: set
# FETCHCONTENT_SOURCE_DIR_MIYOV_ACCESSKIT to an unpacked archive, or to the
# output of third_party/accesskit/build_accesskit.py.
#
# Defines target miyov_accesskit and MIYOV_HAVE_ACCESSKIT. Without it
# (MIYOV_WITH_ACCESSKIT=OFF, or a platform the archive does not cover),
# mv_a11y_tree_attach returns MV_ERROR_UNSUPPORTED and everything else works.

include_guard(GLOBAL)
include(FetchContent)

option(MIYOV_WITH_ACCESSKIT "Publish accessibility trees through AccessKit (UIA / AT-SPI)" ON)

# Plain variables, not cache entries: an existing build folder must pick up
# a new pin (a cached SHA-256 would keep the old one and fail the download).
# For a local build of the library use FETCHCONTENT_SOURCE_DIR_MIYOV_ACCESSKIT.
set(MIYOV_ACCESSKIT_VERSION "0.24.0")
set(MIYOV_ACCESSKIT_BUILD "miyov.3")
set(MIYOV_ACCESSKIT_URL
    "https://github.com/RahmatullohIsmoilov/miyov-core/releases/download/accesskit-c-${MIYOV_ACCESSKIT_VERSION}-${MIYOV_ACCESSKIT_BUILD}/accesskit-c-${MIYOV_ACCESSKIT_VERSION}-${MIYOV_ACCESSKIT_BUILD}.zip")
set(MIYOV_ACCESSKIT_SHA256 "d779fd457ccf0babc883f36d9d6fd9f5e24a8b4f466f00016a98fe9ac5c53ab2")
# A local copy of that archive, used instead of the download (checked
# against the same SHA-256): for a private repository, whose release URL
# answers 404 without credentials, fetch it first with
#   gh release download accesskit-c-0.24.0-miyov.3 -R <owner>/miyov-core -p "*.zip" -O accesskit.zip
# and pass -DMIYOV_ACCESSKIT_ARCHIVE=<path> (or set the environment variable).
# A relative path is relative to the source folder.
set(MIYOV_ACCESSKIT_ARCHIVE "$ENV{MIYOV_ACCESSKIT_ARCHIVE}" CACHE FILEPATH
    "Local copy of the prebuilt AccessKit archive (empty: download it)")

set(MIYOV_HAVE_ACCESSKIT OFF)

function(miyov_add_accesskit)
    if(NOT MIYOV_WITH_ACCESSKIT)
        return()
    endif()

    # Which prebuilt library fits this target.
    string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" proc)
    if(proc MATCHES "^(x86_64|amd64|x64)$")
        set(arch x86_64)
    elseif(proc MATCHES "^(arm64|aarch64)$")
        set(arch arm64)
    elseif(proc MATCHES "^(x86|i[3-6]86)$")
        set(arch x86)
    else()
        message(STATUS "MiyovUI: AccessKit has no prebuilt library for ${CMAKE_SYSTEM_PROCESSOR}, a11y attach disabled")
        return()
    endif()
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        set(arch x86)
    endif()
    if(WIN32)
        if(MSVC)
            set(libdir "windows/${arch}/msvc/static")
            set(libname "accesskit.lib")
        else()
            set(libdir "windows/${arch}/mingw/static")
            set(libname "libaccesskit.a")
        endif()
        # synchronization: WaitOnAddress, used by the Rust standard library.
        set(syslibs bcrypt ntdll propsys runtimeobject synchronization uiautomationcore userenv ws2_32)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT arch STREQUAL "arm64")
        set(libdir "linux/${arch}/static")
        set(libname "libaccesskit.a")
        set(syslibs m ${CMAKE_DL_LIBS} Threads::Threads)
        find_package(Threads REQUIRED)
    else()
        message(STATUS "MiyovUI: AccessKit adapter not wired for ${CMAKE_SYSTEM_NAME}/${arch}, a11y attach disabled")
        return()
    endif()

    set(url "${MIYOV_ACCESSKIT_URL}")
    if(MIYOV_ACCESSKIT_ARCHIVE)
        file(TO_CMAKE_PATH "${MIYOV_ACCESSKIT_ARCHIVE}" url)
        if(NOT IS_ABSOLUTE "${url}")
            set(url "${PROJECT_SOURCE_DIR}/${url}")
        endif()
        if(NOT EXISTS "${url}")
            message(FATAL_ERROR "MIYOV_ACCESSKIT_ARCHIVE: ${url} does not exist")
        endif()
    endif()
    FetchContent_Declare(miyov_accesskit
        URL "${url}"
        URL_HASH SHA256=${MIYOV_ACCESSKIT_SHA256}
        # Extraction time, not the archive's: a new pin must relink everything.
        DOWNLOAD_EXTRACT_TIMESTAMP FALSE
        SOURCE_SUBDIR _miyov_none) # download only: the archive's CMakeLists builds from Rust source
    FetchContent_MakeAvailable(miyov_accesskit)
    FetchContent_GetProperties(miyov_accesskit SOURCE_DIR src)

    set(lib "${src}/lib/${libdir}/${libname}")
    if(NOT EXISTS "${lib}" OR NOT EXISTS "${src}/include/accesskit.h")
        message(STATUS "MiyovUI: ${lib} missing from the AccessKit archive, a11y attach disabled")
        return()
    endif()

    add_library(miyov_accesskit STATIC IMPORTED GLOBAL)
    set_target_properties(miyov_accesskit PROPERTIES
        IMPORTED_LOCATION "${lib}"
        INTERFACE_INCLUDE_DIRECTORIES "${src}/include"
        INTERFACE_LINK_LIBRARIES "${syslibs}")
    set(MIYOV_HAVE_ACCESSKIT ON PARENT_SCOPE)
    set(MIYOV_ACCESSKIT_DIR "${src}" PARENT_SCOPE)
endfunction()
