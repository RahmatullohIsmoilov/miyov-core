# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# vexel-core: Layer 1 (libvexel) modules + Layer 2 (vexel-ui) framework.

cmake_minimum_required(VERSION 3.21)

project(VexelCore
    VERSION 0.0.1
    DESCRIPTION "VexelUI core: dual-mode C++20/C11 GUI engine"
    HOMEPAGE_URL "https://vexelui.dev"
    LANGUAGES C CXX)

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
option(VEXEL_ENABLE_SANITIZERS "Build with AddressSanitizer + UndefinedBehaviorSanitizer (MSVC: ASan only)" OFF)
option(VEXEL_BUILD_PYTHON "Build nanobind Python bindings (vexel, vexel.core)" OFF)
option(VEXEL_BUILD_FRAMEWORK "Build the Layer 2 vexel-ui framework target" ON)
option(VEXEL_BUILD_EXAMPLES "Build examples" ${PROJECT_IS_TOP_LEVEL})
option(VEXEL_BUILD_TESTS "Build tests and CI gates (C11 header check, size gate)" ${PROJECT_IS_TOP_LEVEL})
option(VEXEL_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
option(BUILD_SHARED_LIBS "Build Layer 1/2 modules as shared libraries" OFF)
set(VEXEL_MAX_BINARY_BYTES "5000000" CACHE STRING "Ceiling for the stripped hello_window binary (bytes)")

if(VEXEL_BUILD_PYTHON AND VEXEL_ENABLE_SANITIZERS)
    message(FATAL_ERROR
        "VEXEL_BUILD_PYTHON and VEXEL_ENABLE_SANITIZERS cannot be combined: an ASan-instrumented "
        "extension needs the sanitizer runtime preloaded into the Python interpreter.")
endif()
if(VEXEL_BUILD_PYTHON AND NOT VEXEL_BUILD_FRAMEWORK)
    message(FATAL_ERROR "VEXEL_BUILD_PYTHON requires VEXEL_BUILD_FRAMEWORK=ON")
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
include(VexelCompilerOptions)
vexel_setup_sanitizers()

find_package(Threads REQUIRED)

# ---------------------------------------------------------------------------
# Module helper
# ---------------------------------------------------------------------------
# vexel_add_module(<target> <EXPORT_TAG> <private-src-dir> SOURCES ... DEPENDS ...)
#   - public include dir: include/ (C11 ABI headers only)
#   - private include dir: the module's own src/ directory
#   - VX_BUILDING_<TAG> while compiling, VX_STATIC for static builds
function(vexel_add_module target tag private_dir)
    cmake_parse_arguments(ARG "" "" "SOURCES;DEPENDS" ${ARGN})
    add_library(${target} ${ARG_SOURCES})
    string(REPLACE "vexel-" "" short_name "${target}")
    add_library(Vexel::${short_name} ALIAS ${target})
    target_include_directories(${target}
        PUBLIC
            $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
        PRIVATE
            ${private_dir})
    target_compile_definitions(${target} PRIVATE VX_BUILDING_${tag})
    if(NOT BUILD_SHARED_LIBS)
        target_compile_definitions(${target} PUBLIC VX_STATIC)
    endif()
    if(ARG_DEPENDS)
        target_link_libraries(${target} PUBLIC ${ARG_DEPENDS})
    endif()
    set_target_properties(${target} PROPERTIES
        EXPORT_NAME ${short_name}
        VERSION ${PROJECT_VERSION}
        SOVERSION ${PROJECT_VERSION_MAJOR})
    vexel_configure_target(${target})
    set_property(GLOBAL APPEND PROPERTY VEXEL_INSTALL_TARGETS ${target})
endfunction()

include(GNUInstallDirs)

# ---------------------------------------------------------------------------
# Layer 1: libvexel (each module is link-independent of every other module
# and of Layer 2; they share only vexel-base)
# ---------------------------------------------------------------------------
set(VEXEL_LIB_DIR "${PROJECT_SOURCE_DIR}/src/lib")

vexel_add_module(vexel-base BASE "${VEXEL_LIB_DIR}/base"
    SOURCES "${VEXEL_LIB_DIR}/base/base.cpp")

vexel_add_module(vexel-window WINDOW "${VEXEL_LIB_DIR}/window"
    SOURCES "${VEXEL_LIB_DIR}/window/window.cpp"
    DEPENDS vexel-base Threads::Threads)

vexel_add_module(vexel-render RENDER "${VEXEL_LIB_DIR}/render"
    SOURCES
        "${VEXEL_LIB_DIR}/render/canvas.cpp"
        "${VEXEL_LIB_DIR}/render/render_pass.cpp"
    DEPENDS vexel-base Threads::Threads)

vexel_add_module(vexel-text TEXT "${VEXEL_LIB_DIR}/text"
    SOURCES "${VEXEL_LIB_DIR}/text/text.cpp"
    DEPENDS vexel-base)

vexel_add_module(vexel-layout LAYOUT "${VEXEL_LIB_DIR}/layout"
    SOURCES "${VEXEL_LIB_DIR}/layout/layout.cpp"
    DEPENDS vexel-base)

vexel_add_module(vexel-a11y A11Y "${VEXEL_LIB_DIR}/a11y"
    SOURCES "${VEXEL_LIB_DIR}/a11y/a11y.cpp"
    DEPENDS vexel-base)

# ---------------------------------------------------------------------------
# Layer 2: vexel-ui (framework). Builds strictly on the public C11 ABI: its
# private include dir is src/framework only, never src/lib.
# ---------------------------------------------------------------------------
if(VEXEL_BUILD_FRAMEWORK)
    vexel_add_module(vexel-ui UI "${PROJECT_SOURCE_DIR}/src/framework"
        SOURCES
            "${PROJECT_SOURCE_DIR}/src/framework/app.cpp"
            "${PROJECT_SOURCE_DIR}/src/framework/plugin_registry.cpp"
        DEPENDS vexel-window vexel-render vexel-text vexel-layout vexel-a11y)
endif()

# ---------------------------------------------------------------------------
# Subprojects
# ---------------------------------------------------------------------------
if(VEXEL_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(VEXEL_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(VEXEL_BUILD_PYTHON)
    add_subdirectory(bindings/python)
endif()

# ---------------------------------------------------------------------------
# Install + find_package(VexelCore) export (consumed by vexel-pro)
# ---------------------------------------------------------------------------
include(CMakePackageConfigHelpers)
get_property(vexel_install_targets GLOBAL PROPERTY VEXEL_INSTALL_TARGETS)

install(TARGETS ${vexel_install_targets}
    EXPORT VexelCoreTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY include/vexel DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT VexelCoreTargets
    NAMESPACE Vexel::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/VexelCore)

configure_package_config_file(
    "${PROJECT_SOURCE_DIR}/cmake/VexelCoreConfig.cmake.in"
    "${PROJECT_BINARY_DIR}/VexelCoreConfig.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/VexelCore)
write_basic_package_version_file(
    "${PROJECT_BINARY_DIR}/VexelCoreConfigVersion.cmake"
    COMPATIBILITY SameMinorVersion)
install(FILES
    "${PROJECT_BINARY_DIR}/VexelCoreConfig.cmake"
    "${PROJECT_BINARY_DIR}/VexelCoreConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/VexelCore)

message(STATUS "VexelCore ${PROJECT_VERSION}: sanitizers=${VEXEL_ENABLE_SANITIZERS} "
               "python=${VEXEL_BUILD_PYTHON} framework=${VEXEL_BUILD_FRAMEWORK} "
               "shared=${BUILD_SHARED_LIBS}")
