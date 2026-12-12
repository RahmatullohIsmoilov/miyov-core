# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# Phase 1 platform dependencies for vexel-window and vexel-render.
#
#   Blend2D (Zlib license)  CPU rasterizer for the SOFTWARE backend. Built
#                           from source (static, no JIT) via FetchContent at a
#                           pinned commit. Offline: point
#                           FETCHCONTENT_SOURCE_DIR_BLEND2D at a checkout.
#   X11  (Linux)            libX11 headers: apt install libx11-dev
#   Wayland (Linux)         libwayland-dev, wayland-protocols (>= 1.32),
#                           wayland-scanner
#   Vulkan (Linux)          headers only (libvulkan-dev / Vulkan-Headers); the
#                           loader is opened at runtime with dlopen, so the
#                           binary runs where Vulkan is missing.
#   Windows                 d2d1, d3d11, dxgi, dcomp, dwmapi (Windows SDK)
#
# Each Linux backend is optional: missing development packages disable it
# with a status message, and the runtime falls back (Wayland -> X11 ->
# headless; Vulkan -> Blend2D).

include_guard(GLOBAL)
include(FetchContent)

option(VEXEL_WITH_X11 "Build the X11 window backend (Linux)" ON)
option(VEXEL_WITH_WAYLAND "Build the Wayland window backend (Linux)" ON)
option(VEXEL_WITH_VULKAN "Build the Vulkan render backend (Linux)" ON)
option(VEXEL_REQUIRE_LINUX_BACKENDS
    "Fail configuration on Linux unless X11, Wayland and Vulkan are all found (CI)" OFF)

set(VEXEL_BLEND2D_COMMIT "58ca9460b4138af6e793184682e9324e0a8053b2"
    CACHE STRING "Pinned Blend2D commit (zlib license)")

# ---------------------------------------------------------------------------
# Blend2D
# ---------------------------------------------------------------------------
function(vexel_add_blend2d)
    find_package(blend2d CONFIG QUIET)
    if(TARGET blend2d::blend2d)
        message(STATUS "VexelUI: using installed Blend2D")
        return()
    endif()
    set(BLEND2D_STATIC ON CACHE BOOL "" FORCE)
    set(BLEND2D_NO_JIT ON CACHE BOOL "" FORCE)      # smaller binary, no asmjit
    set(BLEND2D_NO_INSTALL ON CACHE BOOL "" FORCE)
    set(BLEND2D_TEST OFF CACHE BOOL "" FORCE)
    set(BLEND2D_DEMOS OFF CACHE BOOL "" FORCE)
    set(BLEND2D_NO_NATVIS ON CACHE BOOL "" FORCE)
    FetchContent_Declare(blend2d
        GIT_REPOSITORY https://github.com/blend2d/blend2d.git
        GIT_TAG ${VEXEL_BLEND2D_COMMIT}
        GIT_SHALLOW FALSE)
    FetchContent_MakeAvailable(blend2d)
    if(NOT TARGET blend2d::blend2d)
        add_library(blend2d::blend2d ALIAS blend2d)
    endif()
    # Third-party code: never let our -Werror policy reach it.
    set_target_properties(blend2d PROPERTIES POSITION_INDEPENDENT_CODE ON)
endfunction()

# ---------------------------------------------------------------------------
# Linux display servers
# ---------------------------------------------------------------------------
set(VEXEL_HAVE_X11 OFF)
set(VEXEL_HAVE_WAYLAND OFF)
set(VEXEL_HAVE_VULKAN OFF)

if(UNIX AND NOT APPLE)
    if(VEXEL_WITH_X11)
        find_package(X11 QUIET)
        if(X11_FOUND)
            set(VEXEL_HAVE_X11 ON)
        else()
            message(STATUS "VexelUI: X11 headers not found, X11 backend disabled (apt install libx11-dev)")
        endif()
    endif()

    if(VEXEL_WITH_WAYLAND)
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(VEXEL_WAYLAND_CLIENT QUIET IMPORTED_TARGET wayland-client)
            pkg_check_modules(VEXEL_WAYLAND_PROTOCOLS QUIET wayland-protocols>=1.32)
            pkg_get_variable(VEXEL_WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
            pkg_get_variable(VEXEL_WAYLAND_SCANNER_BIN wayland-scanner wayland_scanner)
        endif()
        if(NOT VEXEL_WAYLAND_SCANNER_BIN)
            find_program(VEXEL_WAYLAND_SCANNER_BIN wayland-scanner)
        endif()
        if(VEXEL_WAYLAND_CLIENT_FOUND AND VEXEL_WAYLAND_PROTOCOLS_FOUND AND VEXEL_WAYLAND_SCANNER_BIN)
            set(VEXEL_HAVE_WAYLAND ON)
        else()
            message(STATUS "VexelUI: Wayland disabled (need libwayland-dev, wayland-protocols>=1.32, wayland-scanner)")
        endif()
    endif()

    if(VEXEL_WITH_VULKAN AND (VEXEL_HAVE_X11 OR VEXEL_HAVE_WAYLAND))
        find_package(Vulkan QUIET)
        if(TARGET Vulkan::Headers)
            set(VEXEL_HAVE_VULKAN ON)
        else()
            message(STATUS "VexelUI: Vulkan headers not found, Vulkan backend disabled (apt install libvulkan-dev)")
        endif()
    endif()

    if(VEXEL_REQUIRE_LINUX_BACKENDS AND NOT (VEXEL_HAVE_X11 AND VEXEL_HAVE_WAYLAND AND VEXEL_HAVE_VULKAN))
        message(FATAL_ERROR "VEXEL_REQUIRE_LINUX_BACKENDS: x11=${VEXEL_HAVE_X11} "
            "wayland=${VEXEL_HAVE_WAYLAND} vulkan=${VEXEL_HAVE_VULKAN}")
    endif()
endif()

# vexel_wayland_protocols(<out-var-sources> <out-var-include-dir>)
#   Generates client headers + glue code for the protocols vexel uses.
function(vexel_wayland_protocols out_sources out_include)
    set(dir "${VEXEL_WAYLAND_PROTOCOLS_DIR}")
    set(gen "${CMAKE_BINARY_DIR}/wayland-protocols")
    file(MAKE_DIRECTORY "${gen}")
    if(EXISTS "${dir}/stable/tablet/tablet-v2.xml")
        set(tablet "${dir}/stable/tablet/tablet-v2.xml")
    else()
        set(tablet "${dir}/unstable/tablet/tablet-unstable-v2.xml")
    endif()
    set(xmls
        "${dir}/stable/xdg-shell/xdg-shell.xml"
        "${dir}/stable/viewporter/viewporter.xml"
        "${dir}/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml"
        "${dir}/staging/fractional-scale/fractional-scale-v1.xml"
        "${dir}/staging/cursor-shape/cursor-shape-v1.xml"
        "${tablet}") # cursor-shape references zwp_tablet_tool_v2
    set(sources "")
    foreach(xml IN LISTS xmls)
        get_filename_component(name "${xml}" NAME_WE)
        if(name STREQUAL "tablet-v2")
            set(name "tablet-unstable-v2")
        endif()
        set(header "${gen}/${name}-client-protocol.h")
        set(code "${gen}/${name}-protocol.c")
        add_custom_command(OUTPUT "${header}"
            COMMAND "${VEXEL_WAYLAND_SCANNER_BIN}" client-header "${xml}" "${header}"
            DEPENDS "${xml}" VERBATIM)
        add_custom_command(OUTPUT "${code}"
            COMMAND "${VEXEL_WAYLAND_SCANNER_BIN}" private-code "${xml}" "${code}"
            DEPENDS "${xml}" "${header}" VERBATIM)
        list(APPEND sources "${header}" "${code}")
        # Generated code is third-party: no project warning policy.
        set_source_files_properties("${code}" PROPERTIES COMPILE_OPTIONS "-w")
    endforeach()
    set(${out_sources} "${sources}" PARENT_SCOPE)
    set(${out_include} "${gen}" PARENT_SCOPE)
endfunction()

# vexel_link_system(<target> <imported-target>)
#   Link a third-party target and mark its headers as SYSTEM so their
#   warnings never trip -Werror.
function(vexel_link_system target dep)
    get_target_property(inc ${dep} INTERFACE_INCLUDE_DIRECTORIES)
    if(inc)
        target_include_directories(${target} SYSTEM PRIVATE ${inc})
    endif()
    target_link_libraries(${target} PRIVATE ${dep})
endfunction()
