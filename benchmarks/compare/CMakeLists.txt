# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# Comparison benchmark, the parts in C++. build.py builds these and the
# others (Tauri, Electron) and puts everything into one folder.
cmake_minimum_required(VERSION 3.24)
project(miyov_compare LANGUAGES C CXX)
if(NOT WIN32)
    message(FATAL_ERROR "The comparison benchmark runs on Windows")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Nobody has to ship a C++ runtime next to the program.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)

set(MIYOV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(MIYOV_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(../.. miyov-core)
include(../../cmake/MiyovCompilerOptions.cmake)

add_executable(compare compare.cpp)
target_link_libraries(compare PRIVATE winmm user32 gdi32 advapi32)
miyov_configure_target(compare)

add_executable(app_miyov WIN32 miyov/main.cpp)
target_link_libraries(app_miyov PRIVATE miyov-ui)
if(MSVC)
    target_link_options(app_miyov PRIVATE /ENTRY:mainCRTStartup)
endif()
miyov_configure_target(app_miyov)

add_executable(app_win32 WIN32 win32/main.cpp)
target_link_libraries(app_win32 PRIVATE d2d1 dwrite dwmapi user32)
miyov_configure_target(app_win32)

include(FetchContent)
FetchContent_Declare(imgui
    URL https://github.com/ocornut/imgui/archive/refs/tags/v1.92.9.tar.gz
    SOURCE_SUBDIR no-cmake)
FetchContent_MakeAvailable(imgui)
add_library(imgui STATIC
    "${imgui_SOURCE_DIR}/imgui.cpp" "${imgui_SOURCE_DIR}/imgui_draw.cpp" "${imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${imgui_SOURCE_DIR}/imgui_widgets.cpp" "${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp")
target_include_directories(imgui SYSTEM PUBLIC "${imgui_SOURCE_DIR}" "${imgui_SOURCE_DIR}/backends")
add_executable(app_imgui WIN32 imgui/main.cpp)
target_link_libraries(app_imgui PRIVATE imgui d3d11 d3dcompiler dxgi dwmapi user32 gdi32 imm32)
miyov_configure_target(app_imgui)

if(MINGW)
    target_link_options(compare PRIVATE -municode)
    target_link_options(app_win32 PRIVATE -municode)
    target_link_options(app_imgui PRIVATE -municode)
endif()

# Qt as its own binary packages have it: with DLLs.
find_package(Qt6 COMPONENTS Widgets)
if(Qt6_FOUND)
    add_executable(app_qt WIN32 qt/main.cpp)
    set_target_properties(app_qt PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
    target_link_libraries(app_qt PRIVATE Qt6::Widgets)
endif()
