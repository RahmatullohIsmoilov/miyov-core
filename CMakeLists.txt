# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# miyov-core: Layer 1 (libmiyov) modules + Layer 2 (miyov-ui) framework.
#
# Static libraries by default. BUILD_SHARED_LIBS=ON builds shared ones, which
# apps that load plugins need: one per module, or all of them in a single
# library with MIYOV_SINGLE_LIBRARY=ON. `cmake --install` sets up
# find_package(MiyovCore) for each kind.

cmake_minimum_required(VERSION 3.24)

project(MiyovCore
    VERSION 0.1.0
    DESCRIPTION "MiyovUI core: dual-mode C++20/C11 GUI engine"
    HOMEPAGE_URL "https://github.com/RahmatullohIsmoilov/miyov-core"
    LANGUAGES C CXX)

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
option(MIYOV_ENABLE_SANITIZERS "Build with AddressSanitizer + UndefinedBehaviorSanitizer (MSVC: ASan only)" OFF)
option(MIYOV_BUILD_PYTHON "Build the nanobind Python module" OFF)
option(MIYOV_BUILD_FRAMEWORK "Build the Layer 2 miyov-ui framework target" ON)
option(MIYOV_BUILD_EXAMPLES "Build examples" ${PROJECT_IS_TOP_LEVEL})
option(MIYOV_BUILD_TESTS "Build tests and CI gates (C11 header check, size gate)" ${PROJECT_IS_TOP_LEVEL})
option(MIYOV_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
option(BUILD_SHARED_LIBS "Build Layer 1/2 modules as shared libraries" OFF)
option(MIYOV_SINGLE_LIBRARY "Shared build: one library (libmiyov.so, miyov.dll) instead of one per module" OFF)
option(MIYOV_SYSTEM_DEPS "Use installed HarfBuzz, FreeType, SheenBidi, libunibreak and Blend2D (vcpkg)" OFF)
option(MIYOV_INSTALL "Add install rules for find_package(MiyovCore)" ${PROJECT_IS_TOP_LEVEL})
set(MIYOV_MAX_BINARY_BYTES "5000000" CACHE STRING "Ceiling for the stripped hello_window binary (bytes)")

if(MIYOV_BUILD_PYTHON AND MIYOV_ENABLE_SANITIZERS
   AND NOT (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU"))
    message(FATAL_ERROR
        "MIYOV_BUILD_PYTHON and MIYOV_ENABLE_SANITIZERS can be combined only with GCC on Linux: an "
        "ASan-instrumented extension needs the sanitizer runtime preloaded into the Python interpreter.")
endif()
if(MIYOV_SINGLE_LIBRARY AND NOT BUILD_SHARED_LIBS)
    message(FATAL_ERROR "MIYOV_SINGLE_LIBRARY requires BUILD_SHARED_LIBS=ON")
endif()
if(MIYOV_BUILD_PYTHON AND NOT MIYOV_BUILD_FRAMEWORK)
    message(FATAL_ERROR "MIYOV_BUILD_PYTHON requires MIYOV_BUILD_FRAMEWORK=ON")
endif()

# ---------------------------------------------------------------------------
# Language standards and global settings
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")
include(CMakePackageConfigHelpers)
include(GNUInstallDirs)
include(MiyovCompilerOptions)
include(MiyovPlatform)
include(MiyovText)
include(MiyovA11y)
include(MiyovLicenses)
miyov_setup_sanitizers()
miyov_setup_size()
# After the sanitizer flags so third-party code is instrumented consistently.
miyov_add_blend2d()
miyov_add_text_dependencies()
miyov_add_accesskit()

find_package(Threads REQUIRED)

# ---------------------------------------------------------------------------
# Module helper
# ---------------------------------------------------------------------------
# miyov_add_module(<target> <EXPORT_TAG> <private-src-dir> SOURCES ... DEPENDS ...)
#   - public include dir: include/ (C11 ABI headers only)
#   - private include dir: the module's own src/ directory
#   - MV_BUILDING_<TAG> while compiling, MV_STATIC for static builds
#
# The code is in ${target}${MIYOV_IMPL}. Usually that is <target> itself. With
# MIYOV_SINGLE_LIBRARY it is an object library, all of them are linked into
# `miyov`, and <target> is an interface library that links `miyov`, so apps
# and tests name the same targets in every kind of build.
set(MIYOV_IMPL "")
if(MIYOV_SINGLE_LIBRARY)
    set(MIYOV_IMPL "-objects")
    add_library(miyov SHARED)
    add_library(Miyov::miyov ALIAS miyov)
endif()

# Install and export rules shared by every library target.
function(miyov_install_library target)
    if(MIYOV_INSTALL)
        install(TARGETS ${target} EXPORT MiyovCoreTargets
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
            LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
            ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    endif()
endfunction()

function(miyov_shared_properties target)
    set_target_properties(${target} PROPERTIES
        VERSION ${PROJECT_VERSION}
        SOVERSION ${PROJECT_VERSION_MAJOR})
    miyov_export_only_api(${target})
    # Modules find each other next to themselves.
    if(BUILD_SHARED_LIBS AND UNIX AND NOT APPLE)
        set_target_properties(${target} PROPERTIES INSTALL_RPATH "$ORIGIN")
    endif()
endfunction()

function(miyov_add_module target tag private_dir)
    cmake_parse_arguments(ARG "" "" "SOURCES;DEPENDS" ${ARGN})
    set(impl ${target}${MIYOV_IMPL})
    string(REPLACE "miyov-" "" short_name "${target}")
    if(MIYOV_SINGLE_LIBRARY)
        add_library(${impl} OBJECT ${ARG_SOURCES})
        target_link_libraries(miyov PRIVATE ${impl})
        add_library(${target} INTERFACE)
        target_link_libraries(${target} INTERFACE miyov)
        # One library: every module's functions are exported, none imported.
        target_compile_definitions(${impl} PRIVATE MV_BUILDING_BASE MV_BUILDING_WINDOW MV_BUILDING_RENDER
            MV_BUILDING_TEXT MV_BUILDING_LAYOUT MV_BUILDING_A11Y MV_BUILDING_UI)
        list(TRANSFORM ARG_DEPENDS REPLACE "^(miyov-.+)$" "\\1${MIYOV_IMPL}")
    else()
        add_library(${impl} ${ARG_SOURCES})
        target_compile_definitions(${impl} PRIVATE MV_BUILDING_${tag})
        miyov_shared_properties(${impl})
    endif()
    add_library(Miyov::${short_name} ALIAS ${target})
    set_target_properties(${target} PROPERTIES EXPORT_NAME ${short_name})
    target_include_directories(${impl}
        PUBLIC
            "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
            "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
        PRIVATE
            "${PROJECT_SOURCE_DIR}/src/common"
            ${private_dir})
    if(NOT BUILD_SHARED_LIBS)
        target_compile_definitions(${impl} PUBLIC MV_STATIC)
    endif()
    if(ARG_DEPENDS)
        target_link_libraries(${impl} PUBLIC ${ARG_DEPENDS})
    endif()
    miyov_configure_target(${impl})
    miyov_install_library(${target})
endfunction()

# ---------------------------------------------------------------------------
# Layer 1: libmiyov (each module is link-independent of every other module
# and of Layer 2; they share only miyov-base)
# ---------------------------------------------------------------------------
set(MIYOV_LIB_DIR "${PROJECT_SOURCE_DIR}/src/lib")

miyov_add_module(miyov-base BASE "${MIYOV_LIB_DIR}/base"
    SOURCES "${MIYOV_LIB_DIR}/base/base.cpp")

miyov_add_module(miyov-window WINDOW "${MIYOV_LIB_DIR}/window"
    SOURCES
        "${MIYOV_LIB_DIR}/window/window.cpp"
        "${MIYOV_LIB_DIR}/window/keymap.cpp"
        "${MIYOV_LIB_DIR}/window/backend_headless.cpp"
        "${MIYOV_LIB_DIR}/window/backend_win32.cpp"
        "${MIYOV_LIB_DIR}/window/screen_bounds_win32.cpp"
        "${MIYOV_LIB_DIR}/window/clipboard_win32.cpp"
        "${MIYOV_LIB_DIR}/window/backend_x11.cpp"
        "${MIYOV_LIB_DIR}/window/backend_wayland.cpp"
        "${MIYOV_LIB_DIR}/window/dnd.cpp"
        "${MIYOV_LIB_DIR}/window/dnd_win32.cpp"
        "${MIYOV_LIB_DIR}/window/desktop.cpp"
        "${MIYOV_LIB_DIR}/window/desktop_win32.cpp"
        "${MIYOV_LIB_DIR}/window/desktop_linux.cpp"
        "${MIYOV_LIB_DIR}/window/dbus.cpp"
        "${MIYOV_LIB_DIR}/window/desktop_extras.cpp"
        "${MIYOV_LIB_DIR}/window/print.cpp"
    DEPENDS miyov-base Threads::Threads)
miyov_prefer_size(miyov-window${MIYOV_IMPL})

miyov_add_module(miyov-render RENDER "${MIYOV_LIB_DIR}/render"
    SOURCES
        "${MIYOV_LIB_DIR}/render/canvas.cpp"
        "${MIYOV_LIB_DIR}/render/render_pass.cpp"
        "${MIYOV_LIB_DIR}/render/backend_software.cpp"
        "${MIYOV_LIB_DIR}/render/backend_d2d.cpp"
        "${MIYOV_LIB_DIR}/render/backend_vulkan.cpp"
    DEPENDS miyov-base Threads::Threads)
miyov_link_system(miyov-render${MIYOV_IMPL} blend2d::blend2d)

if(WIN32)
    foreach(t miyov-window${MIYOV_IMPL} miyov-render${MIYOV_IMPL})
        target_compile_definitions(${t} PRIVATE
            WINVER=0x0A00 _WIN32_WINNT=0x0A00 UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    endforeach()
    # ole32/shell32/comctl32/shlwapi for drag and drop, dialogs and
    # the tray icon (WinRT toasts load combase.dll at run time).
    target_link_libraries(miyov-window${MIYOV_IMPL} PRIVATE user32 dwmapi advapi32 imm32 ole32 oleaut32 shell32 uuid gdi32
        comdlg32 winspool)
    target_link_libraries(miyov-render${MIYOV_IMPL} PRIVATE user32 gdi32 d2d1 d3d11 dxgi dxguid dcomp)
endif()
if(MIYOV_HAVE_X11)
    foreach(t miyov-window${MIYOV_IMPL} miyov-render${MIYOV_IMPL})
        target_compile_definitions(${t} PRIVATE MIYOV_HAVE_X11)
        miyov_use_headers(${t} X11::X11)
    endforeach()
endif()
if(MIYOV_HAVE_WAYLAND)
    miyov_wayland_protocols(miyov_wl_sources miyov_wl_include)
    target_sources(miyov-window${MIYOV_IMPL} PRIVATE ${miyov_wl_sources})
    # Only the core protocol (wayland.xml) for the software renderer's
    # buffers.
    set(miyov_wl_core ${miyov_wl_sources})
    list(FILTER miyov_wl_core INCLUDE REGEX "/wayland-(client-)?protocol\\.[ch]$")
    if(NOT MIYOV_SINGLE_LIBRARY) # there miyov-window's copy serves both
        target_sources(miyov-render${MIYOV_IMPL} PRIVATE ${miyov_wl_core})
    endif()
    foreach(t miyov-window${MIYOV_IMPL} miyov-render${MIYOV_IMPL})
        target_compile_definitions(${t} PRIVATE MIYOV_HAVE_WAYLAND)
        target_include_directories(${t} SYSTEM PRIVATE ${miyov_wl_include})
        miyov_use_headers(${t} miyov_wayland_client)
    endforeach()
    if(MIYOV_HAVE_XKBCOMMON)
        target_compile_definitions(miyov-window${MIYOV_IMPL} PRIVATE MIYOV_HAVE_XKBCOMMON)
        miyov_use_headers(miyov-window${MIYOV_IMPL} miyov_xkbcommon)
    endif()
endif()
if(MIYOV_HAVE_VULKAN)
    target_compile_definitions(miyov-render${MIYOV_IMPL} PRIVATE MIYOV_HAVE_VULKAN)
    miyov_use_headers(miyov-render${MIYOV_IMPL} Vulkan::Headers)
    target_link_libraries(miyov-render${MIYOV_IMPL} PRIVATE ${CMAKE_DL_LIBS})
endif()
message(STATUS "MiyovUI backends: x11=${MIYOV_HAVE_X11} wayland=${MIYOV_HAVE_WAYLAND} xkbcommon=${MIYOV_HAVE_XKBCOMMON} "
               "vulkan=${MIYOV_HAVE_VULKAN} direct2d=${WIN32} software=blend2d")

miyov_add_module(miyov-text TEXT "${MIYOV_LIB_DIR}/text"
    SOURCES
        "${MIYOV_LIB_DIR}/text/text.cpp"
        "${MIYOV_LIB_DIR}/text/fonts.cpp"
        "${MIYOV_LIB_DIR}/text/system_fonts.cpp"
        "${MIYOV_LIB_DIR}/text/atlas.cpp"
        "${MIYOV_LIB_DIR}/text/shaper.cpp"
        "${MIYOV_LIB_DIR}/text/layout_query.cpp"
    DEPENDS miyov-base)
foreach(dep IN LISTS MIYOV_TEXT_DEPENDENCIES)
    miyov_link_system(miyov-text${MIYOV_IMPL} ${dep})
endforeach()
if(WIN32)
    target_compile_definitions(miyov-text${MIYOV_IMPL} PRIVATE
        WINVER=0x0A00 _WIN32_WINNT=0x0A00 UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(miyov-text${MIYOV_IMPL} PRIVATE dwrite)
elseif(MIYOV_HAVE_FONTCONFIG)
    target_compile_definitions(miyov-text${MIYOV_IMPL} PRIVATE MIYOV_HAVE_FONTCONFIG)
    miyov_use_headers(miyov-text${MIYOV_IMPL} Fontconfig::Fontconfig)
endif()
if(MIYOV_HAVE_PNG_GLYPHS)
    target_compile_definitions(miyov-text${MIYOV_IMPL} PRIVATE MIYOV_HAVE_PNG_GLYPHS)
endif()
message(STATUS "MiyovUI text: harfbuzz ${MIYOV_HARFBUZZ_TAG}, freetype ${MIYOV_FREETYPE_TAG}, "
               "fontconfig=${MIYOV_HAVE_FONTCONFIG}, png glyphs=${MIYOV_HAVE_PNG_GLYPHS}")

miyov_add_module(miyov-layout LAYOUT "${MIYOV_LIB_DIR}/layout"
    SOURCES "${MIYOV_LIB_DIR}/layout/layout.cpp" "${MIYOV_LIB_DIR}/layout/solver.cpp"
    DEPENDS miyov-base)

miyov_add_module(miyov-a11y A11Y "${MIYOV_LIB_DIR}/a11y"
    SOURCES "${MIYOV_LIB_DIR}/a11y/a11y.cpp"
    DEPENDS miyov-base)
if(MIYOV_HAVE_ACCESSKIT)
    target_compile_definitions(miyov-a11y${MIYOV_IMPL} PRIVATE MIYOV_HAVE_ACCESSKIT)
    miyov_link_system(miyov-a11y${MIYOV_IMPL} miyov_accesskit)
endif()
if(WIN32)
    target_compile_definitions(miyov-a11y${MIYOV_IMPL} PRIVATE
        WINVER=0x0A00 _WIN32_WINNT=0x0A00 UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(miyov-a11y${MIYOV_IMPL} PRIVATE user32)
endif()
message(STATUS "MiyovUI a11y: accesskit=${MIYOV_HAVE_ACCESSKIT} (${MIYOV_ACCESSKIT_VERSION}-${MIYOV_ACCESSKIT_BUILD})")

# ---------------------------------------------------------------------------
# Layer 2: miyov-ui (framework). Builds strictly on the public C11 ABI: its
# private include dir is src/framework only, never src/lib.
# ---------------------------------------------------------------------------
if(MIYOV_BUILD_FRAMEWORK)
    miyov_add_module(miyov-ui UI "${PROJECT_SOURCE_DIR}/src/framework"
        SOURCES
            "${PROJECT_SOURCE_DIR}/src/framework/app.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/paint.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/plugin_registry.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/signal.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/theme.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/ui_window.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/widget.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/widget_text_input.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/widgets_basic.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/widgets_popup.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/widgets_pack.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/widget_tree_view.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/widget_table.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/widgets_menu.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/widget_spin_box.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/widget_text_area.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/widgets_pickers.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/widgets_scroll.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/desktop_ui.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/dialogs_ui.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/style.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/animation.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/widgets_pack2.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/widget_toast.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/widget_combo_box.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/widget_calendar.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/model.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/i18n.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/inspector.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/print_ui.cpp"
        DEPENDS miyov-window miyov-render miyov-text miyov-layout miyov-a11y)
    miyov_prefer_size(miyov-ui${MIYOV_IMPL})
endif()

# ---------------------------------------------------------------------------
# `cmake --install`, then find_package(MiyovCore). A static library also needs
# the ones it uses for the final link: they are installed with it, or with
# MIYOV_SYSTEM_DEPS found again by MiyovCoreConfig.cmake.
# ---------------------------------------------------------------------------
if(MIYOV_SINGLE_LIBRARY)
    target_include_directories(miyov INTERFACE
        "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
    set_target_properties(miyov PROPERTIES EXPORT_NAME miyov LINKER_LANGUAGE CXX)
    miyov_shared_properties(miyov)
    miyov_install_library(miyov)
endif()
if(MIYOV_INSTALL)
    set(miyov_cmake_dir "${CMAKE_INSTALL_LIBDIR}/cmake/MiyovCore")
    set(miyov_bundled_accesskit OFF)
    if(NOT BUILD_SHARED_LIBS)
        if(NOT MIYOV_SYSTEM_DEPS)
            foreach(dep IN ITEMS blend2d miyov_harfbuzz miyov_freetype miyov_libpng miyov_zlib
                                 miyov_sheenbidi miyov_libunibreak)
                if(TARGET ${dep})
                    miyov_install_library(${dep})
                endif()
            endforeach()
        endif()
        if(MIYOV_HAVE_ACCESSKIT)
            set(miyov_bundled_accesskit ON)
            get_target_property(miyov_accesskit_file miyov_accesskit IMPORTED_LOCATION)
            get_target_property(miyov_accesskit_syslibs miyov_accesskit INTERFACE_LINK_LIBRARIES)
            set(miyov_accesskit_name
                "${CMAKE_STATIC_LIBRARY_PREFIX}miyov_accesskit${CMAKE_STATIC_LIBRARY_SUFFIX}")
            install(FILES "${miyov_accesskit_file}" DESTINATION ${CMAKE_INSTALL_LIBDIR}
                RENAME "${miyov_accesskit_name}")
        endif()
    endif()
    miyov_third_party_licenses("${CMAKE_CURRENT_BINARY_DIR}/THIRD_PARTY_LICENSES.txt")
    install(DIRECTORY include/miyov DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    install(FILES LICENSE NOTICE "${CMAKE_CURRENT_BINARY_DIR}/THIRD_PARTY_LICENSES.txt"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/miyov-core)
    install(EXPORT MiyovCoreTargets NAMESPACE Miyov:: DESTINATION ${miyov_cmake_dir})
    set(miyov_libdir "${CMAKE_INSTALL_LIBDIR}")
    configure_package_config_file(cmake/MiyovCoreConfig.cmake.in
        "${CMAKE_CURRENT_BINARY_DIR}/MiyovCoreConfig.cmake" INSTALL_DESTINATION ${miyov_cmake_dir}
        PATH_VARS miyov_libdir)
    write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/MiyovCoreConfigVersion.cmake"
        COMPATIBILITY SameMajorVersion)
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/MiyovCoreConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/MiyovCoreConfigVersion.cmake"
        DESTINATION ${miyov_cmake_dir})
endif()

# ---------------------------------------------------------------------------
# Subprojects
# ---------------------------------------------------------------------------
if(MIYOV_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(MIYOV_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(MIYOV_BUILD_PYTHON)
    add_subdirectory(bindings/python)
endif()

message(STATUS "MiyovCore ${PROJECT_VERSION}: sanitizers=${MIYOV_ENABLE_SANITIZERS} "
               "python=${MIYOV_BUILD_PYTHON} framework=${MIYOV_BUILD_FRAMEWORK} "
               "shared=${BUILD_SHARED_LIBS}")
