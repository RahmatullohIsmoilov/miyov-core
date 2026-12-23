# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# Platform dependencies for miyov-window and miyov-render.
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

option(MIYOV_WITH_X11 "Build the X11 window backend (Linux)" ON)
option(MIYOV_WITH_WAYLAND "Build the Wayland window backend (Linux)" ON)
option(MIYOV_WITH_VULKAN "Build the Vulkan render backend (Linux)" ON)
option(MIYOV_REQUIRE_LINUX_BACKENDS
    "Fail configuration on Linux unless X11, Wayland and Vulkan are all found (CI)" OFF)

set(MIYOV_BLEND2D_COMMIT "58ca9460b4138af6e793184682e9324e0a8053b2"
    CACHE STRING "Pinned Blend2D commit (zlib license)")

# ---------------------------------------------------------------------------
# Blend2D
# ---------------------------------------------------------------------------
function(miyov_add_blend2d)
    if(MIYOV_SYSTEM_DEPS)
        find_package(blend2d CONFIG REQUIRED)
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
        GIT_TAG ${MIYOV_BLEND2D_COMMIT}
        GIT_SHALLOW FALSE)
    FetchContent_MakeAvailable(blend2d)
    if(NOT TARGET blend2d::blend2d)
        add_library(blend2d::blend2d ALIAS blend2d)
    endif()
    # Third-party code: never let our -Werror policy reach it.
    set_target_properties(blend2d PROPERTIES POSITION_INDEPENDENT_CODE ON OUTPUT_NAME miyov_blend2d)
endfunction()

# ---------------------------------------------------------------------------
# Linux display servers
# ---------------------------------------------------------------------------
set(MIYOV_HAVE_X11 OFF)
set(MIYOV_HAVE_WAYLAND OFF)
set(MIYOV_HAVE_VULKAN OFF)

if(UNIX AND NOT APPLE)
    if(MIYOV_WITH_X11)
        find_package(X11 QUIET)
        if(X11_FOUND)
            set(MIYOV_HAVE_X11 ON)
        else()
            message(STATUS "MiyovUI: X11 headers not found, X11 backend disabled (apt install libx11-dev)")
        endif()
    endif()

    if(MIYOV_WITH_WAYLAND)
        # pkg-config is preferred, but Ubuntu does not install it by default,
        # so every piece also has a plain file lookup. Each missing piece is
        # named on its own in the status message.
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(MIYOV_WAYLAND_CLIENT QUIET IMPORTED_TARGET wayland-client)
            pkg_check_modules(MIYOV_WAYLAND_PROTOCOLS QUIET wayland-protocols)
            if(MIYOV_WAYLAND_PROTOCOLS_FOUND)
                pkg_get_variable(MIYOV_WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
            endif()
            pkg_get_variable(MIYOV_WAYLAND_SCANNER_BIN wayland-scanner wayland_scanner)
        endif()

        if(TARGET PkgConfig::MIYOV_WAYLAND_CLIENT)
            add_library(miyov_wayland_client INTERFACE IMPORTED GLOBAL)
            target_link_libraries(miyov_wayland_client INTERFACE PkgConfig::MIYOV_WAYLAND_CLIENT)
        else()
            find_path(MIYOV_WAYLAND_CLIENT_INCLUDE_DIR wayland-client.h)
            find_library(MIYOV_WAYLAND_CLIENT_LIBRARY wayland-client)
            if(MIYOV_WAYLAND_CLIENT_INCLUDE_DIR AND MIYOV_WAYLAND_CLIENT_LIBRARY)
                add_library(miyov_wayland_client INTERFACE IMPORTED GLOBAL)
                set_target_properties(miyov_wayland_client PROPERTIES
                    INTERFACE_INCLUDE_DIRECTORIES "${MIYOV_WAYLAND_CLIENT_INCLUDE_DIR}"
                    INTERFACE_LINK_LIBRARIES "${MIYOV_WAYLAND_CLIENT_LIBRARY}")
            endif()
        endif()

        if(NOT MIYOV_WAYLAND_PROTOCOLS_DIR OR NOT EXISTS "${MIYOV_WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml")
            unset(MIYOV_WAYLAND_PROTOCOLS_DIR)
            unset(MIYOV_WAYLAND_PROTOCOLS_DIR CACHE)
            find_path(MIYOV_WAYLAND_PROTOCOLS_DIR stable/xdg-shell/xdg-shell.xml
                PATHS /usr/share/wayland-protocols /usr/local/share/wayland-protocols
                PATH_SUFFIXES share/wayland-protocols)
        endif()

        if(NOT MIYOV_WAYLAND_SCANNER_BIN)
            find_program(MIYOV_WAYLAND_SCANNER_BIN wayland-scanner)
        endif()

        # The core protocol: its wl_*_interface descriptions are compiled in,
        # because libwayland-client is opened at run time.
        find_file(MIYOV_WAYLAND_XML wayland.xml
            HINTS "${MIYOV_WAYLAND_PROTOCOLS_DIR}/../wayland"
            PATH_SUFFIXES share/wayland)

        # Every protocol file the backend needs. cursor-shape-v1 is the
        # newest one (wayland-protocols 1.32). tablet-v2 may be in stable/ or
        # unstable/ depending on the release.
        set(missing "")
        if(NOT TARGET miyov_wayland_client)
            list(APPEND missing "wayland-client library and headers (apt install libwayland-dev)")
        endif()
        if(NOT MIYOV_WAYLAND_XML)
            list(APPEND missing "wayland.xml (apt install libwayland-dev)")
        endif()
        if(NOT MIYOV_WAYLAND_SCANNER_BIN)
            list(APPEND missing "wayland-scanner program (apt install libwayland-bin)")
        endif()
        if(NOT MIYOV_WAYLAND_PROTOCOLS_DIR)
            list(APPEND missing "wayland-protocols XML files (apt install wayland-protocols)")
        else()
            foreach(xml IN ITEMS
                    "stable/viewporter/viewporter.xml"
                    "unstable/xdg-decoration/xdg-decoration-unstable-v1.xml"
                    "staging/fractional-scale/fractional-scale-v1.xml"
                    "staging/cursor-shape/cursor-shape-v1.xml"
                    "staging/xdg-activation/xdg-activation-v1.xml"
                    "unstable/text-input/text-input-unstable-v3.xml"
                    "unstable/tablet/tablet-unstable-v2.xml|stable/tablet/tablet-v2.xml")
                string(REPLACE "|" ";" choices "${xml}")
                set(found OFF)
                foreach(choice IN LISTS choices)
                    if(EXISTS "${MIYOV_WAYLAND_PROTOCOLS_DIR}/${choice}")
                        set(found ON)
                    endif()
                endforeach()
                if(NOT found)
                    list(GET choices 0 first)
                    list(APPEND missing "${first} in ${MIYOV_WAYLAND_PROTOCOLS_DIR} (wayland-protocols 1.32 or newer)")
                endif()
            endforeach()
        endif()

        # xkbcommon turns Wayland key codes into text (keymap, dead keys and
        # compose sequences). Optional: without it Wayland windows still get
        # MV_EVENT_KEY and IME text from text-input-v3, but no typed text.
        set(MIYOV_HAVE_XKBCOMMON OFF)
        if(PkgConfig_FOUND)
            pkg_check_modules(MIYOV_XKBCOMMON QUIET IMPORTED_TARGET xkbcommon)
        endif()
        if(TARGET PkgConfig::MIYOV_XKBCOMMON)
            add_library(miyov_xkbcommon INTERFACE IMPORTED GLOBAL)
            target_link_libraries(miyov_xkbcommon INTERFACE PkgConfig::MIYOV_XKBCOMMON)
            set(MIYOV_HAVE_XKBCOMMON ON)
        else()
            find_path(MIYOV_XKBCOMMON_INCLUDE_DIR xkbcommon/xkbcommon.h)
            find_library(MIYOV_XKBCOMMON_LIBRARY xkbcommon)
            if(MIYOV_XKBCOMMON_INCLUDE_DIR AND MIYOV_XKBCOMMON_LIBRARY)
                add_library(miyov_xkbcommon INTERFACE IMPORTED GLOBAL)
                set_target_properties(miyov_xkbcommon PROPERTIES
                    INTERFACE_INCLUDE_DIRECTORIES "${MIYOV_XKBCOMMON_INCLUDE_DIR}"
                    INTERFACE_LINK_LIBRARIES "${MIYOV_XKBCOMMON_LIBRARY}")
                set(MIYOV_HAVE_XKBCOMMON ON)
            else()
                message(STATUS "MiyovUI: xkbcommon not found, Wayland windows get no typed text (apt install libxkbcommon-dev)")
            endif()
        endif()

        if(missing STREQUAL "")
            set(MIYOV_HAVE_WAYLAND ON)
            message(STATUS "MiyovUI: Wayland protocols from ${MIYOV_WAYLAND_PROTOCOLS_DIR}, scanner ${MIYOV_WAYLAND_SCANNER_BIN}")
        else()
            string(REPLACE ";" "; " missing "${missing}")
            message(STATUS "MiyovUI: Wayland disabled, missing: ${missing}")
        endif()
    endif()

    if(MIYOV_WITH_VULKAN AND (MIYOV_HAVE_X11 OR MIYOV_HAVE_WAYLAND))
        find_package(Vulkan QUIET)
        if(NOT TARGET Vulkan::Headers)
            # FindVulkan also wants the loader library, which is opened at
            # run time here: the headers alone are enough.
            find_path(MIYOV_VULKAN_INCLUDE_DIR vulkan/vulkan.h)
            if(MIYOV_VULKAN_INCLUDE_DIR)
                add_library(Vulkan::Headers INTERFACE IMPORTED GLOBAL)
                set_target_properties(Vulkan::Headers PROPERTIES
                    INTERFACE_INCLUDE_DIRECTORIES "${MIYOV_VULKAN_INCLUDE_DIR}")
            endif()
        endif()
        if(TARGET Vulkan::Headers)
            set(MIYOV_HAVE_VULKAN ON)
        else()
            message(STATUS "MiyovUI: Vulkan headers not found, Vulkan backend disabled (apt install libvulkan-dev)")
        endif()
    endif()

    if(MIYOV_REQUIRE_LINUX_BACKENDS AND NOT (MIYOV_HAVE_X11 AND MIYOV_HAVE_WAYLAND AND MIYOV_HAVE_VULKAN))
        message(FATAL_ERROR "MIYOV_REQUIRE_LINUX_BACKENDS: x11=${MIYOV_HAVE_X11} "
            "wayland=${MIYOV_HAVE_WAYLAND} vulkan=${MIYOV_HAVE_VULKAN}")
    endif()
endif()

# miyov_wayland_protocols(<out-var-sources> <out-var-include-dir>)
#   Generates client headers + glue code for the protocols miyov uses.
function(miyov_wayland_protocols out_sources out_include)
    set(dir "${MIYOV_WAYLAND_PROTOCOLS_DIR}")
    set(gen "${CMAKE_BINARY_DIR}/wayland-protocols")
    file(MAKE_DIRECTORY "${gen}")
    # First existing location of each protocol file (tablet-v2 is in stable/
    # since wayland-protocols 1.36, and only in unstable/ before).
    set(xmls "")
    foreach(xml IN ITEMS
            "stable/xdg-shell/xdg-shell.xml"
            "stable/viewporter/viewporter.xml"
            "unstable/xdg-decoration/xdg-decoration-unstable-v1.xml"
            "staging/fractional-scale/fractional-scale-v1.xml"
            "staging/cursor-shape/cursor-shape-v1.xml"
            "staging/xdg-activation/xdg-activation-v1.xml"
            "unstable/text-input/text-input-unstable-v3.xml"
            "unstable/tablet/tablet-unstable-v2.xml|stable/tablet/tablet-v2.xml") # cursor-shape references zwp_tablet_tool_v2
        string(REPLACE "|" ";" choices "${xml}")
        foreach(choice IN LISTS choices)
            if(EXISTS "${dir}/${choice}")
                list(APPEND xmls "${dir}/${choice}")
                break()
            endif()
        endforeach()
    endforeach()
    list(APPEND xmls "${MIYOV_WAYLAND_XML}")
    set(sources "")
    foreach(xml IN LISTS xmls)
        get_filename_component(name "${xml}" NAME_WE)
        if(name STREQUAL "tablet-v2")
            set(name "tablet-unstable-v2")
        endif()
        set(header "${gen}/${name}-client-protocol.h")
        set(code "${gen}/${name}-protocol.c")
        add_custom_command(OUTPUT "${header}"
            COMMAND "${MIYOV_WAYLAND_SCANNER_BIN}" client-header "${xml}" "${header}"
            DEPENDS "${xml}" VERBATIM)
        add_custom_command(OUTPUT "${code}"
            COMMAND "${MIYOV_WAYLAND_SCANNER_BIN}" private-code "${xml}" "${code}"
            DEPENDS "${xml}" "${header}" VERBATIM)
        list(APPEND sources "${header}" "${code}")
        # Generated code is third-party: no project warning policy.
        set_source_files_properties("${code}" PROPERTIES COMPILE_OPTIONS "-w")
    endforeach()
    set(${out_sources} "${sources}" PARENT_SCOPE)
    set(${out_include} "${gen}" PARENT_SCOPE)
endfunction()

# miyov_use_headers(<target> <imported-target>)
#   Only the headers of a library that is opened at run time
#   (src/common/linux): its public include folders as SYSTEM, no link.
function(miyov_use_headers target dep)
    target_include_directories(${target} SYSTEM PRIVATE
        "$<TARGET_PROPERTY:${dep},INTERFACE_INCLUDE_DIRECTORIES>")
    target_link_libraries(${target} PRIVATE ${CMAKE_DL_LIBS})
endfunction()

# miyov_link_system(<target> <imported-target>)
#   Link a third-party target and mark its headers as SYSTEM so their
#   warnings never trip -Werror.
function(miyov_link_system target dep)
    get_target_property(inc ${dep} INTERFACE_INCLUDE_DIRECTORIES)
    if(inc)
        target_include_directories(${target} SYSTEM PRIVATE ${inc})
    endif()
    target_link_libraries(${target} PRIVATE ${dep})
endfunction()
