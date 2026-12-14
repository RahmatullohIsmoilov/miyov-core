# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# AccessKit (accesskit-c 0.24.0, MIT OR Apache-2.0) for vexel-a11y: exposes
# the vexel accessibility tree to Windows UI Automation and Linux AT-SPI.
#
# The release archive ships prebuilt static libraries (Rust), so no Rust
# toolchain is needed. It is downloaded once per build tree, pinned by
# SHA-256. Offline builds: set FETCHCONTENT_SOURCE_DIR_VEXEL_ACCESSKIT to an
# unpacked accesskit-c-0.24.0 directory.
#
# Defines target vexel_accesskit and VEXEL_HAVE_ACCESSKIT. Without it
# (VEXEL_WITH_ACCESSKIT=OFF, or a platform the archive does not cover),
# vx_a11y_tree_attach returns VX_ERROR_UNSUPPORTED and everything else works.

include_guard(GLOBAL)
include(FetchContent)

option(VEXEL_WITH_ACCESSKIT "Publish accessibility trees through AccessKit (UIA / AT-SPI)" ON)

set(VEXEL_ACCESSKIT_VERSION "0.24.0" CACHE STRING "Pinned accesskit-c release")
set(VEXEL_ACCESSKIT_SHA256 "648da01c966ad94aef91d15b3af3ffb1f988c137368608b441e3ca4e949cc186"
    CACHE STRING "SHA-256 of the pinned accesskit-c release archive")

set(VEXEL_HAVE_ACCESSKIT OFF)

function(vexel_add_accesskit)
    if(NOT VEXEL_WITH_ACCESSKIT)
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
        message(STATUS "VexelUI: AccessKit has no prebuilt library for ${CMAKE_SYSTEM_PROCESSOR}, a11y attach disabled")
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
        message(STATUS "VexelUI: AccessKit adapter not wired for ${CMAKE_SYSTEM_NAME}/${arch}, a11y attach disabled")
        return()
    endif()

    FetchContent_Declare(vexel_accesskit
        URL "https://github.com/AccessKit/accesskit-c/releases/download/${VEXEL_ACCESSKIT_VERSION}/accesskit-c-${VEXEL_ACCESSKIT_VERSION}.zip"
        URL_HASH SHA256=${VEXEL_ACCESSKIT_SHA256}
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR _vexel_none) # download only: the archive's CMakeLists builds from Rust source
    FetchContent_MakeAvailable(vexel_accesskit)
    FetchContent_GetProperties(vexel_accesskit SOURCE_DIR src)

    set(lib "${src}/lib/${libdir}/${libname}")
    if(NOT EXISTS "${lib}" OR NOT EXISTS "${src}/include/accesskit.h")
        message(STATUS "VexelUI: ${lib} missing from the AccessKit archive, a11y attach disabled")
        return()
    endif()

    add_library(vexel_accesskit STATIC IMPORTED GLOBAL)
    set_target_properties(vexel_accesskit PROPERTIES
        IMPORTED_LOCATION "${lib}"
        INTERFACE_INCLUDE_DIRECTORIES "${src}/include"
        INTERFACE_LINK_LIBRARIES "${syslibs}")
    set(VEXEL_HAVE_ACCESSKIT ON PARENT_SCOPE)
    set(VEXEL_ACCESSKIT_DIR "${src}" PARENT_SCOPE)
endfunction()
