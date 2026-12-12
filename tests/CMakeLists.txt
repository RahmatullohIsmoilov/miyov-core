# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors

set(VEXEL_PUBLIC_HEADERS base window render text layout a11y vexel)
set(gen_dir "${CMAKE_CURRENT_BINARY_DIR}/header_check")

# ---------------------------------------------------------------------------
# Gate 1: every public header compiles standalone as strict ISO C11
# (-std=c11, no GNU extensions, -Wpedantic -Werror) and as C++20.
# Built as part of ALL, so any regular build fails on a header violation.
# ---------------------------------------------------------------------------
set(c_sources "")
set(cxx_sources "")
foreach(h IN LISTS VEXEL_PUBLIC_HEADERS)
    set(body "/* Generated: strict standalone check for <vexel/${h}.h>. */\n#include <vexel/${h}.h>\n#include <vexel/${h}.h> /* include guard */\nint vx_header_check_${h}(void);\nint vx_header_check_${h}(void) { return (sizeof(vx_result) == 4U && VX_VERSION_MAJOR(VX_API_VERSION) < 1024U) ? 0 : 1; }\n")
    file(CONFIGURE OUTPUT "${gen_dir}/c11_${h}.c" CONTENT "${body}" @ONLY)
    file(CONFIGURE OUTPUT "${gen_dir}/cxx20_${h}.cpp" CONTENT "${body}" @ONLY)
    list(APPEND c_sources "${gen_dir}/c11_${h}.c")
    list(APPEND cxx_sources "${gen_dir}/cxx20_${h}.cpp")
endforeach()

add_library(vexel-c11-header-check OBJECT ${c_sources})
set_target_properties(vexel-c11-header-check PROPERTIES
    C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_include_directories(vexel-c11-header-check PRIVATE "${PROJECT_SOURCE_DIR}/include")
vexel_configure_target(vexel-c11-header-check)
if(NOT MSVC)
    target_compile_options(vexel-c11-header-check PRIVATE -pedantic-errors)
endif()

add_library(vexel-cxx-header-check OBJECT ${cxx_sources})
set_target_properties(vexel-cxx-header-check PROPERTIES
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_include_directories(vexel-cxx-header-check PRIVATE "${PROJECT_SOURCE_DIR}/include")
vexel_configure_target(vexel-cxx-header-check)

# ---------------------------------------------------------------------------
# Unit tests. Each Layer 1 test links ONLY its own module, proving the
# modules are link-independent (in particular vexel-window never needs
# vexel-ui).
# ---------------------------------------------------------------------------
# LeakSanitizer is unavailable on Windows; MSVC ASan aborts if asked for it.
if(WIN32)
    set(VEXEL_SANITIZER_ENV "UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1")
else()
    set(VEXEL_SANITIZER_ENV
        "ASAN_OPTIONS=detect_leaks=1:abort_on_error=1:strict_string_checks=1"
        "UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1")
endif()
# Unit tests run on the headless window backend and the CPU renderer so they
# are deterministic and need no display. Native backends are exercised by the
# native_* tests below.
set(VEXEL_TEST_ENV ${VEXEL_SANITIZER_ENV}
    "VEXEL_WINDOW_BACKEND=headless" "VEXEL_RENDER_BACKEND=software")

function(vexel_add_test name)
    cmake_parse_arguments(ARG "" "" "SOURCES;LIBS" ${ARGN})
    add_executable(${name} ${ARG_SOURCES})
    target_link_libraries(${name} PRIVATE ${ARG_LIBS})
    target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    vexel_configure_target(${name})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES
        TIMEOUT 60
        ENVIRONMENT "${VEXEL_TEST_ENV}")
endfunction()

vexel_add_test(test_window_standalone SOURCES test_window_standalone.cpp LIBS vexel-window)
# Same test at 150%: logical vs physical sizes, damage and hitboxes.
add_test(NAME test_window_standalone.scale150 COMMAND test_window_standalone)
set_tests_properties(test_window_standalone.scale150 PROPERTIES
    TIMEOUT 60
    ENVIRONMENT "${VEXEL_TEST_ENV};VEXEL_SCALE=1.5")
vexel_add_test(test_render SOURCES test_render.cpp LIBS vexel-render)
vexel_add_test(test_layout SOURCES test_layout.cpp LIBS vexel-layout)
vexel_add_test(test_text_a11y SOURCES test_text_a11y.cpp LIBS vexel-text vexel-a11y)

if(VEXEL_BUILD_FRAMEWORK)
    vexel_add_test(test_plugins SOURCES test_plugins.cpp LIBS vexel-ui)

    # A pure C11 program consuming the whole ABI and linking every module.
    vexel_add_test(test_c11_consumer SOURCES c11_consumer.c LIBS vexel-ui)
    set_target_properties(test_c11_consumer PROPERTIES
        C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
    if(NOT MSVC)
        target_compile_options(test_c11_consumer PRIVATE -pedantic-errors)
    endif()

    # Gate 2: Layer 2 sources use only public headers.
    add_test(NAME layering
        COMMAND ${CMAKE_COMMAND}
            -DFRAMEWORK_DIR=${PROJECT_SOURCE_DIR}/src/framework
            -P ${PROJECT_SOURCE_DIR}/cmake/CheckLayering.cmake)
endif()

# Gate 3: stripped hello_window must stay under the size ceiling. The
# budget is for optimized builds: Debug and sanitizer builds skip it.
if(TARGET hello_window)
    if(NOT VEXEL_ENABLE_SANITIZERS AND NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
        add_test(NAME binary_size.hello_window
            COMMAND ${CMAKE_COMMAND}
                -DBINARY=$<TARGET_FILE:hello_window>
                -DOUT=${CMAKE_CURRENT_BINARY_DIR}/hello_window.stripped$<TARGET_FILE_SUFFIX:hello_window>
                -DSTRIP=${CMAKE_STRIP}
                -DMAX_BYTES=${VEXEL_MAX_BINARY_BYTES}
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckBinarySize.cmake)
    endif()
    add_test(NAME run.hello_window COMMAND hello_window --frames 5)
    set_tests_properties(run.hello_window PROPERTIES
        TIMEOUT 30
        ENVIRONMENT "${VEXEL_TEST_ENV}")

    # Gate 4: idle budget (< 20 MB RSS, ~0% CPU) after the first frame.
    # The 20 MB counts VexelUI's own memory, not the GPU driver's: an Intel
    # iGPU driver alone holds ~13-17 MB in any D3D11 process. Windows always
    # has a desktop, so there it measures the real window and Direct2D on
    # WARP (VEXEL_D3D_DRIVER=warp: the same code path with a driver of known
    # size), and budget.gpu.* reports the hardware run apart, failing only on
    # CPU. Linux runs headless here because a display is not guaranteed; CI
    # repeats it on X11 and Wayland. Sanitizer runtimes inflate RSS, so skip
    # it there.
    if(WIN32)
        set(VEXEL_BUDGET_ENV ${VEXEL_SANITIZER_ENV} "VEXEL_D3D_DRIVER=warp")
        set(VEXEL_GPU_BUDGET_ENV ${VEXEL_SANITIZER_ENV})
    else()
        set(VEXEL_BUDGET_ENV ${VEXEL_TEST_ENV})
    endif()
    if(NOT VEXEL_ENABLE_SANITIZERS)
        add_test(NAME budget.idle.hello_window COMMAND hello_window --measure-idle 2)
        set_tests_properties(budget.idle.hello_window PROPERTIES
            TIMEOUT 30
            ENVIRONMENT "${VEXEL_BUDGET_ENV}")
        # Same budget after maximize, sidebar animation and restore (twice):
        # memory must come back down after real use, not only at startup.
        add_test(NAME budget.idle_after_use.hello_window
                 COMMAND hello_window --exercise --measure-idle 2 --mem-report)
        set_tests_properties(budget.idle_after_use.hello_window PROPERTIES
            TIMEOUT 40
            ENVIRONMENT "${VEXEL_BUDGET_ENV}")
        if(WIN32)
            add_test(NAME budget.gpu.idle_after_use.hello_window
                     COMMAND hello_window --exercise --measure-idle 2 --mem-report --memory-info-only)
            set_tests_properties(budget.gpu.idle_after_use.hello_window PROPERTIES
                TIMEOUT 40
                ENVIRONMENT "${VEXEL_GPU_BUDGET_ENV}")
        endif()
    endif()
endif()

# ---------------------------------------------------------------------------
# Native chrome tests: real OS windows driven by synthetic input (SendInput on
# Windows, XTest on X11). They move windows on the desktop, so they carry the
# "native" label and the default test presets exclude them. Run them with
#   ctest --preset windows-native     (Windows)
#   ctest --preset linux-native       (Linux, needs X11 + an EWMH WM)
# They exit 77 (skipped) when no display is available.
# ---------------------------------------------------------------------------
function(vexel_add_native_test name)
    cmake_parse_arguments(ARG "" "" "SOURCES;LIBS;ENV" ${ARGN})
    if(NOT TARGET ${name})
        add_executable(${name} ${ARG_SOURCES})
        target_link_libraries(${name} PRIVATE vexel-window vexel-render ${ARG_LIBS})
        target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/native")
        vexel_configure_target(${name})
    endif()
endfunction()

if(WIN32)
    vexel_add_native_test(test_chrome_win32 SOURCES native/test_chrome_win32.cpp LIBS user32 gdi32 dwmapi advapi32)
    add_test(NAME native.chrome.win32 COMMAND test_chrome_win32)
    set_tests_properties(native.chrome.win32 PROPERTIES
        LABELS native TIMEOUT 300 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
elseif(VEXEL_HAVE_X11 AND X11_XTest_FOUND)
    vexel_add_native_test(test_chrome_x11 SOURCES native/test_chrome_x11.cpp)
    target_compile_definitions(test_chrome_x11 PRIVATE VEXEL_HAVE_X11)
    target_include_directories(test_chrome_x11 SYSTEM PRIVATE ${X11_INCLUDE_DIR})
    target_link_libraries(test_chrome_x11 PRIVATE ${X11_LIBRARIES} ${X11_XTest_LIB})
    foreach(scale 1.0 1.5)
        add_test(NAME native.chrome.x11.scale${scale} COMMAND test_chrome_x11)
        set_tests_properties(native.chrome.x11.scale${scale} PROPERTIES
            LABELS native TIMEOUT 300 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE
            ENVIRONMENT "VEXEL_WINDOW_BACKEND=x11;VEXEL_SCALE=${scale}")
    endforeach()
endif()
