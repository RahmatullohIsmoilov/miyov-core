# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors

set(MIYOV_PUBLIC_HEADERS base window desktop print render text layout a11y ui i18n testing miyov)
set(gen_dir "${CMAKE_CURRENT_BINARY_DIR}/header_check")

# ---------------------------------------------------------------------------
# Gate 1: every public header compiles standalone as strict ISO C11
# (-std=c11, no GNU extensions, -Wpedantic -Werror) and as C++20.
# Built as part of ALL, so any regular build fails on a header violation.
# ---------------------------------------------------------------------------
set(c_sources "")
set(cxx_sources "")
foreach(h IN LISTS MIYOV_PUBLIC_HEADERS)
    set(body "/* Generated: strict standalone check for <miyov/${h}.h>. */\n#include <miyov/${h}.h>\n#include <miyov/${h}.h> /* include guard */\nint mv_header_check_${h}(void);\nint mv_header_check_${h}(void) { return (sizeof(mv_result) == 4U && MV_VERSION_MAJOR(MV_API_VERSION) < 1024U) ? 0 : 1; }\n")
    file(CONFIGURE OUTPUT "${gen_dir}/c11_${h}.c" CONTENT "${body}" @ONLY)
    file(CONFIGURE OUTPUT "${gen_dir}/cxx20_${h}.cpp" CONTENT "${body}" @ONLY)
    list(APPEND c_sources "${gen_dir}/c11_${h}.c")
    list(APPEND cxx_sources "${gen_dir}/cxx20_${h}.cpp")
endforeach()

add_library(miyov-c11-header-check OBJECT ${c_sources})
set_target_properties(miyov-c11-header-check PROPERTIES
    C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_include_directories(miyov-c11-header-check PRIVATE "${PROJECT_SOURCE_DIR}/include")
miyov_configure_target(miyov-c11-header-check)
if(NOT MSVC)
    target_compile_options(miyov-c11-header-check PRIVATE -pedantic-errors)
endif()

add_library(miyov-cxx-header-check OBJECT ${cxx_sources})
set_target_properties(miyov-cxx-header-check PROPERTIES
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_include_directories(miyov-cxx-header-check PRIVATE "${PROJECT_SOURCE_DIR}/include")
miyov_configure_target(miyov-cxx-header-check)

# ---------------------------------------------------------------------------
# Unit tests. Each Layer 1 test links ONLY its own module, proving the
# modules are link-independent (in particular miyov-window never needs
# miyov-ui).
# ---------------------------------------------------------------------------
# LeakSanitizer is unavailable on Windows; MSVC ASan aborts if asked for it.
if(WIN32)
    set(MIYOV_SANITIZER_ENV "UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1")
else()
    set(MIYOV_SANITIZER_ENV
        "ASAN_OPTIONS=detect_leaks=1:abort_on_error=1:strict_string_checks=1"
        "UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1")
endif()
# Unit tests run on the headless window backend and the CPU renderer so they
# are deterministic and need no display. Native backends are exercised by the
# native_* tests below.
set(MIYOV_TEST_ENV ${MIYOV_SANITIZER_ENV}
    "MIYOV_WINDOW_BACKEND=headless" "MIYOV_RENDER_BACKEND=software"
    # Phase 6: never read the desktop's accent or motion settings, never
    # reach a real printer.
    "MIYOV_APPEARANCE=off" "MIYOV_PRINT_BACKEND=none")

function(miyov_add_test name)
    cmake_parse_arguments(ARG "" "" "SOURCES;LIBS" ${ARGN})
    add_executable(${name} ${ARG_SOURCES})
    target_link_libraries(${name} PRIVATE ${ARG_LIBS})
    target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    miyov_configure_target(${name})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES
        TIMEOUT 60
        ENVIRONMENT "${MIYOV_TEST_ENV}")
endfunction()

miyov_add_test(test_window_standalone SOURCES test_window_standalone.cpp LIBS miyov-window)
# Same test at 150%: logical vs physical sizes, damage and hitboxes.
add_test(NAME test_window_standalone.scale150 COMMAND test_window_standalone)
set_tests_properties(test_window_standalone.scale150 PROPERTIES
    TIMEOUT 60
    ENVIRONMENT "${MIYOV_TEST_ENV};MIYOV_SCALE=1.5")
# Phase 5 desktop integration, Layer 1 only: owned windows, loop tasks,
# drag and drop between windows, and every service missing (no session bus).
miyov_add_test(test_desktop_window SOURCES test_desktop_window.cpp LIBS miyov-window)
# Linux: the D-Bus and helper paths end to end on a private session bus:
# no services, a fake zenity, then mock portal / tray host / notification
# services (tools/mock_desktop links miyov-window's private D-Bus client, so
# it needs the static library).
if(UNIX AND NOT APPLE AND NOT BUILD_SHARED_LIBS)
    find_program(MIYOV_DBUS_RUN_SESSION dbus-run-session)
    add_executable(mock_desktop tools/mock_desktop.cpp)
    target_include_directories(mock_desktop PRIVATE "${PROJECT_SOURCE_DIR}/src/lib/window")
    target_link_libraries(mock_desktop PRIVATE miyov-window)
    miyov_configure_target(mock_desktop)
    add_executable(test_desktop_dbus test_desktop_dbus.cpp)
    target_link_libraries(test_desktop_dbus PRIVATE miyov-window)
    target_include_directories(test_desktop_dbus PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/src/lib/window")
    target_compile_definitions(test_desktop_dbus PRIVATE "MIYOV_MOCK_DESKTOP=\"$<TARGET_FILE:mock_desktop>\"")
    add_dependencies(test_desktop_dbus mock_desktop)
    miyov_configure_target(test_desktop_dbus)
    if(MIYOV_DBUS_RUN_SESSION)
        add_test(NAME test_desktop_dbus
                 COMMAND ${MIYOV_DBUS_RUN_SESSION} --config-file=${CMAKE_CURRENT_SOURCE_DIR}/tools/dbus-session.conf
                         -- $<TARGET_FILE:test_desktop_dbus>)
    else()
        add_test(NAME test_desktop_dbus COMMAND test_desktop_dbus)
    endif()
    set_tests_properties(test_desktop_dbus PROPERTIES
        TIMEOUT 120 SKIP_RETURN_CODE 77
        ENVIRONMENT "${MIYOV_TEST_ENV}")
endif()
miyov_add_test(test_render SOURCES test_render.cpp LIBS miyov-render)
miyov_add_test(test_layout SOURCES test_layout.cpp LIBS miyov-layout)

# Layout fuzzing: random flex/grid trees from a fixed seed sequence, checked
# for finite frames, determinism and incremental == fresh solves. Run under
# ASan/UBSan by the sanitizer CI jobs. With clang, -DMIYOV_LIBFUZZER=ON also
# builds a coverage-guided libFuzzer binary:
#   ./build/tests/fuzz_layout -max_total_time=300
miyov_add_test(test_layout_fuzz SOURCES test_layout_fuzz.cpp LIBS miyov-layout)
set_tests_properties(test_layout_fuzz PROPERTIES TIMEOUT 300)
option(MIYOV_LIBFUZZER "Build the libFuzzer layout target (clang only)" OFF)
if(MIYOV_LIBFUZZER AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_executable(fuzz_layout test_layout_fuzz.cpp)
    target_link_libraries(fuzz_layout PRIVATE miyov-layout)
    target_compile_definitions(fuzz_layout PRIVATE MIYOV_LIBFUZZER)
    target_compile_options(fuzz_layout PRIVATE -fsanitize=fuzzer,address,undefined)
    target_link_options(fuzz_layout PRIVATE -fsanitize=fuzzer,address,undefined)
    miyov_configure_target(fuzz_layout)
endif()
miyov_add_test(test_a11y SOURCES test_a11y.cpp LIBS miyov-a11y)

# miyov-text on its own: shaping, wrapping, bidi, carets and selections with
# the subset fonts in tests/fonts (no window, no renderer).
miyov_add_test(test_text SOURCES test_text.cpp LIBS miyov-text)
target_compile_definitions(test_text PRIVATE
    MIYOV_TEST_FONT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fonts"
    MIYOV_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
if(MIYOV_HAVE_PNG_GLYPHS)
    target_compile_definitions(test_text PRIVATE MIYOV_TEST_PNG_GLYPHS)
endif()

# Frame-time budget (16.7 ms) for a long multi-script document scrolled and
# edited headless: shaping (miyov-text), layout (miyov-layout) and software
# painting (miyov-render). Enforced in optimized builds without sanitizers.
miyov_add_test(bench_long_document SOURCES bench_long_document.cpp LIBS miyov-text miyov-layout miyov-render)
target_compile_definitions(bench_long_document PRIVATE
    MIYOV_TEST_FONT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fonts"
    MIYOV_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
if(NOT MIYOV_ENABLE_SANITIZERS)
    target_compile_definitions(bench_long_document PRIVATE
        $<$<CONFIG:Release,RelWithDebInfo,MinSizeRel>:MIYOV_BENCH_ENFORCE>)
endif()
set_tests_properties(bench_long_document PROPERTIES LABELS bench TIMEOUT 300)
add_test(NAME bench_long_document.scale2 COMMAND bench_long_document --scale 2)
set_tests_properties(bench_long_document.scale2 PROPERTIES LABELS bench TIMEOUT 300
    ENVIRONMENT "${MIYOV_TEST_ENV}")

if(MIYOV_BUILD_FRAMEWORK)
    miyov_add_test(test_plugins SOURCES test_plugins.cpp LIBS miyov-ui)
    # The public ABI: struct layout, enum values, functions, struct_size.
    miyov_add_test(test_abi SOURCES test_abi.cpp LIBS miyov-ui)
    target_include_directories(test_abi PRIVATE "${PROJECT_SOURCE_DIR}/src/common")
    miyov_add_test(test_framework SOURCES test_framework.cpp LIBS miyov-ui)
    # Phase 5 in Framework mode: windows, reparenting, pop-outs, widget drag
    # and drop (pointer, keyboard, OS), built-in dialogs, last-window quit.
    miyov_add_test(test_desktop_ui SOURCES test_desktop_ui.cpp LIBS miyov-ui)
    miyov_add_test(test_widget_pack SOURCES test_widget_pack.cpp LIBS miyov-ui)
    miyov_add_test(test_widget_pack2 SOURCES test_widget_pack2.cpp LIBS miyov-ui)
    miyov_add_test(test_app_features SOURCES test_app_features.cpp LIBS miyov-ui)
    # Animations at the refresh rate of the screen, and precise waits.
    miyov_add_test(test_frame_clock SOURCES test_frame_clock.cpp LIBS miyov-ui)
    set_tests_properties(test_frame_clock PROPERTIES RUN_SERIAL TRUE)

    # Section 5.1 budgets for Layer 2 (see bench_framework.cpp): every frame
    # < 16.7 ms with ~600 widgets, long text and a 10,000-row list; input ->
    # present <= 16.7 ms. Enforced in optimized builds without sanitizers.
    miyov_add_test(bench_framework SOURCES bench_framework.cpp LIBS miyov-ui)
    target_compile_definitions(bench_framework PRIVATE
        MIYOV_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
    if(NOT MIYOV_ENABLE_SANITIZERS)
        target_compile_definitions(bench_framework PRIVATE
            $<$<CONFIG:Release,RelWithDebInfo,MinSizeRel>:MIYOV_BENCH_ENFORCE>)
    endif()
    set_tests_properties(bench_framework PROPERTIES LABELS bench TIMEOUT 300)
    add_test(NAME bench_framework.scale1_5 COMMAND bench_framework)
    set_tests_properties(bench_framework.scale1_5 PROPERTIES LABELS bench TIMEOUT 300
        ENVIRONMENT "${MIYOV_TEST_ENV};MIYOV_SCALE=1.5")
    # Reported, not enforced (see bench_framework.cpp).
    add_test(NAME bench_framework.scale2 COMMAND bench_framework)
    set_tests_properties(bench_framework.scale2 PROPERTIES LABELS bench TIMEOUT 300
        ENVIRONMENT "${MIYOV_TEST_ENV};MIYOV_SCALE=2;MIYOV_BENCH_REPORT_ONLY=1")

    # Phase 4: the same budgets for each of the 12 widgets of the core widget
    # pack (see bench_widget_pack.cpp), per widget: worst frame < 16.7 ms and
    # input -> present <= 16.7 ms, at scale 1 and 1.5.
    miyov_add_test(bench_widget_pack SOURCES bench_widget_pack.cpp LIBS miyov-ui)
    if(NOT MIYOV_ENABLE_SANITIZERS)
        target_compile_definitions(bench_widget_pack PRIVATE
            $<$<CONFIG:Release,RelWithDebInfo,MinSizeRel>:MIYOV_BENCH_ENFORCE>)
    endif()
    set_tests_properties(bench_widget_pack PROPERTIES LABELS bench TIMEOUT 300)
    add_test(NAME bench_widget_pack.scale1_5 COMMAND bench_widget_pack)
    set_tests_properties(bench_widget_pack.scale1_5 PROPERTIES LABELS bench TIMEOUT 300
        ENVIRONMENT "${MIYOV_TEST_ENV};MIYOV_SCALE=1.5")
    # Phase 6: the same budgets for widget pack 2 and the app features (see
    # bench_widget_pack2.cpp): each of the 10 widgets, animations and
    # transitions frame by frame, the 5,000-row model, language, accent and
    # theme switches, at scale 1 and 1.5.
    miyov_add_test(bench_widget_pack2 SOURCES bench_widget_pack2.cpp LIBS miyov-ui)
    if(NOT MIYOV_ENABLE_SANITIZERS)
        target_compile_definitions(bench_widget_pack2 PRIVATE
            $<$<CONFIG:Release,RelWithDebInfo,MinSizeRel>:MIYOV_BENCH_ENFORCE>)
    endif()
    set_tests_properties(bench_widget_pack2 PROPERTIES LABELS bench TIMEOUT 300)
    add_test(NAME bench_widget_pack2.scale1_5 COMMAND bench_widget_pack2)
    set_tests_properties(bench_widget_pack2.scale1_5 PROPERTIES LABELS bench TIMEOUT 300
        ENVIRONMENT "${MIYOV_TEST_ENV};MIYOV_SCALE=1.5")

    # first, as on a freshly booted machine. No measured frame may then read a
    # font from disk (resident font pages, mincore), which the first frame and
    # mv_font_prefetch after it have to cover. Runs alone, since page cache
    # residency is system-wide.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_program(MIYOV_FC_LIST fc-list)
        if(MIYOV_FC_LIST)
            add_test(NAME bench_widget_pack.cold_fonts
                COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tools/cold_fonts.sh $<TARGET_FILE:bench_widget_pack>)
            set_tests_properties(bench_widget_pack.cold_fonts PROPERTIES LABELS bench TIMEOUT 300
                RUN_SERIAL TRUE # residency is system-wide: no other process may read fonts meanwhile
                ENVIRONMENT "${MIYOV_TEST_ENV};MIYOV_BENCH_REPORT_ONLY=1;MIYOV_BENCH_COLD_FONTS=1")
            add_test(NAME bench_widget_pack2.cold_fonts
                COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tools/cold_fonts.sh $<TARGET_FILE:bench_widget_pack2>)
            set_tests_properties(bench_widget_pack2.cold_fonts PROPERTIES LABELS bench TIMEOUT 300
                RUN_SERIAL TRUE
                ENVIRONMENT "${MIYOV_TEST_ENV};MIYOV_BENCH_REPORT_ONLY=1;MIYOV_BENCH_COLD_FONTS=1")
        endif()
    endif()

    # A pure C11 program consuming the whole ABI and linking every module.
    miyov_add_test(test_c11_consumer SOURCES c11_consumer.c LIBS miyov-ui)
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

# Shared builds: nothing but the public API is exported.
if(BUILD_SHARED_LIBS)
    if(MSVC)
        find_program(MIYOV_DUMPBIN dumpbin)
        set(MIYOV_EXPORTS_TOOL "${MIYOV_DUMPBIN}")
    else()
        set(MIYOV_EXPORTS_TOOL "${CMAKE_NM}")
    endif()
    if(MIYOV_EXPORTS_TOOL)
        set(libraries miyov-base miyov-window miyov-render miyov-layout miyov-text miyov-a11y miyov-ui)
        if(MIYOV_SINGLE_LIBRARY)
            set(libraries miyov)
        endif()
        foreach(library IN LISTS libraries)
            if(TARGET ${library})
                string(REPLACE "miyov-" "" module "${library}")
                add_test(NAME exports.${module}
                    COMMAND ${CMAKE_COMMAND} -DLIBRARY=$<TARGET_FILE:${library}>
                        "-DTOOL=${MIYOV_EXPORTS_TOOL}" -P ${PROJECT_SOURCE_DIR}/cmake/CheckExports.cmake)
            endif()
        endforeach()
    endif()
endif()

# An installed copy works for a separate project, and with shared libraries
# for a plugin it loads.
if(MIYOV_INSTALL AND MIYOV_BUILD_FRAMEWORK AND NOT MIYOV_ENABLE_SANITIZERS)
    add_test(NAME install.consumer
        COMMAND ${CMAKE_COMMAND} -DBUILD_DIR=${PROJECT_BINARY_DIR}
            -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/consumer
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/consumer
            "-DGENERATOR=${CMAKE_GENERATOR}" "-DBUILD_TYPE=${CMAKE_BUILD_TYPE}"
            "-DC_COMPILER=${CMAKE_C_COMPILER}" "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "-DSHARED=$<BOOL:${BUILD_SHARED_LIBS}>"
            -P ${PROJECT_SOURCE_DIR}/cmake/CheckInstall.cmake)
    set_tests_properties(install.consumer PROPERTIES TIMEOUT 120)
endif()

# Gate 3: stripped hello_window must stay under the size ceiling. The
# budget is for optimized builds: Debug and sanitizer builds skip it.
if(TARGET hello_window)
    if(NOT MIYOV_ENABLE_SANITIZERS AND NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
        add_test(NAME binary_size.hello_window
            COMMAND ${CMAKE_COMMAND}
                -DBINARY=$<TARGET_FILE:hello_window>
                -DOUT=${CMAKE_CURRENT_BINARY_DIR}/hello_window.stripped$<TARGET_FILE_SUFFIX:hello_window>
                -DSTRIP=${CMAKE_STRIP}
                -DMAX_BYTES=${MIYOV_MAX_BINARY_BYTES}
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckBinarySize.cmake)
    endif()
    add_test(NAME run.hello_window COMMAND hello_window --frames 5)
    set_tests_properties(run.hello_window PROPERTIES
        TIMEOUT 30
        ENVIRONMENT "${MIYOV_TEST_ENV}")

    # Gate 4: idle budget (< 20 MB private working set when idle, ~0% CPU).
    # Windows always has a desktop, so there it measures the real window and
    # Direct2D on the machine's GPU driver, driver memory included.
    # budget.own_memory.* repeats it on WARP (MIYOV_D3D_DRIVER=warp), which
    # shows MiyovUI's own share apart from the GPU driver's. Linux runs
    # headless here because a display is not guaranteed; CI repeats it on X11
    # and Wayland. Sanitizer runtimes inflate memory, so skip it there.
    if(WIN32)
        set(MIYOV_BUDGET_ENV ${MIYOV_SANITIZER_ENV})
        # Windows counts process CPU time in 15.6 ms ticks: in a 2 s window
        # one stray tick reads as 0.78% (over the 0.5% budget) even with no
        # wakeup and no frame. 10 s keeps one tick at 0.16%, as in CI.
        set(MIYOV_IDLE_SECONDS 10)
    else()
        set(MIYOV_BUDGET_ENV ${MIYOV_TEST_ENV})
        set(MIYOV_IDLE_SECONDS 2)
    endif()
    if(NOT MIYOV_ENABLE_SANITIZERS)
        add_test(NAME budget.idle.hello_window COMMAND hello_window --measure-idle ${MIYOV_IDLE_SECONDS})
        set_tests_properties(budget.idle.hello_window PROPERTIES
            TIMEOUT 60
            ENVIRONMENT "${MIYOV_BUDGET_ENV}")
        # Same budget after maximize, sidebar animation and restore (twice):
        # memory must come back down after real use, not only at startup.
        add_test(NAME budget.idle_after_use.hello_window
                 COMMAND hello_window --exercise --measure-idle ${MIYOV_IDLE_SECONDS} --mem-report)
        set_tests_properties(budget.idle_after_use.hello_window PROPERTIES
            TIMEOUT 60
            ENVIRONMENT "${MIYOV_BUDGET_ENV}")
        if(WIN32)
            set(MIYOV_OWN_MEMORY_ENV ${MIYOV_SANITIZER_ENV} "MIYOV_D3D_DRIVER=warp")
            add_test(NAME budget.own_memory.hello_window
                     COMMAND hello_window --exercise --measure-idle ${MIYOV_IDLE_SECONDS} --mem-report)
            set_tests_properties(budget.own_memory.hello_window PROPERTIES
                TIMEOUT 60
                ENVIRONMENT "${MIYOV_OWN_MEMORY_ENV}")
        endif()
    endif()
endif()

# Framework mode (Layer 2) budgets, on the widget gallery: the same idle and
# memory rules as Library mode (the 5 MB size budget is enforced for Library
# mode's hello_window; hello_app's size is reported against it, because
# AccessKit's prebuilt screen-reader stack alone is ~4.5 MB on Linux), plus memory with the 10,000-row list
# scrolled (< 30 MB private) and startup to the first presented frame
# (< 100 ms warm, Library and Framework mode). Like the idle budget they run
# on the real desktop on Windows and headless on Linux (CI repeats the
# Linux ones on a real X server, see the native section).
if(TARGET widget_gallery)
    if(NOT MIYOV_ENABLE_SANITIZERS AND NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
        add_test(NAME binary_size.hello_app
            COMMAND ${CMAKE_COMMAND}
                -DBINARY=$<TARGET_FILE:hello_app>
                -DOUT=${CMAKE_CURRENT_BINARY_DIR}/hello_app.stripped$<TARGET_FILE_SUFFIX:hello_app>
                -DSTRIP=${CMAKE_STRIP}
                -DMAX_BYTES=${MIYOV_MAX_BINARY_BYTES}
                -DREPORT_ONLY=ON
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckBinarySize.cmake)
    endif()
    add_test(NAME run.widget_gallery COMMAND widget_gallery --frames 5)
    add_test(NAME run.hello_app COMMAND hello_app --frames 5)
    set_tests_properties(run.widget_gallery run.hello_app PROPERTIES TIMEOUT 30 ENVIRONMENT "${MIYOV_TEST_ENV}")
    if(NOT MIYOV_ENABLE_SANITIZERS)
        add_test(NAME budget.idle.widget_gallery COMMAND widget_gallery --measure-idle ${MIYOV_IDLE_SECONDS})
        add_test(NAME budget.list10k.widget_gallery COMMAND widget_gallery --measure-list 2)
        set_tests_properties(budget.idle.widget_gallery budget.list10k.widget_gallery PROPERTIES
            TIMEOUT 150 RUN_SERIAL TRUE ENVIRONMENT "${MIYOV_BUDGET_ENV}")
        add_test(NAME bench.startup.framework
                 COMMAND bench_framework --startup $<TARGET_FILE:widget_gallery> --startup)
        add_test(NAME bench.startup.library
                 COMMAND bench_framework --startup $<TARGET_FILE:hello_window> --startup)
        set_tests_properties(bench.startup.framework bench.startup.library PROPERTIES
            LABELS bench TIMEOUT 120 RUN_SERIAL TRUE ENVIRONMENT "${MIYOV_BUDGET_ENV}")
    endif()
endif()

# Phase 4: the same budgets on the widget pack gallery (all 12 pack widgets,
# a 2,000-node tree, a 100,000-row table): < 20 MB private and ~0% CPU,
# <= 1 wakeup/s idle; after using every widget with the keyboard (menus,
# tree expanded and paged, table paged to the end, text typed and undone,
# calendar and palette, splitter, tabs, tooltip) < 30 MB private and idle
# again (0% CPU, <= 1 wakeup/s); first frame < 100 ms warm. Per-widget frame
# time and input latency are bench_widget_pack.
if(TARGET widget_pack_gallery)
    add_test(NAME run.widget_pack_gallery COMMAND widget_pack_gallery --frames 5)
    set_tests_properties(run.widget_pack_gallery PROPERTIES TIMEOUT 30 ENVIRONMENT "${MIYOV_TEST_ENV}")
    if(NOT MIYOV_ENABLE_SANITIZERS)
        # Startup first: right after the 50 s load test the CPU is hot and
        # its clock lower, which is not what a user starting the app sees.
        if(TARGET bench_framework)
            add_test(NAME bench.startup.widget_pack
                     COMMAND bench_framework --startup $<TARGET_FILE:widget_pack_gallery> --startup)
            set_tests_properties(bench.startup.widget_pack PROPERTIES
                LABELS bench TIMEOUT 120 RUN_SERIAL TRUE ENVIRONMENT "${MIYOV_BUDGET_ENV}")
        endif()
        add_test(NAME budget.idle.widget_pack_gallery
                 COMMAND widget_pack_gallery --measure-idle ${MIYOV_IDLE_SECONDS})
        add_test(NAME budget.load.widget_pack_gallery
                 COMMAND widget_pack_gallery --measure-load ${MIYOV_IDLE_SECONDS})
        # 150 s: a measurement that saw mouse or keyboard input is taken again.
        set_tests_properties(budget.idle.widget_pack_gallery budget.load.widget_pack_gallery PROPERTIES
            TIMEOUT 150 RUN_SERIAL TRUE ENVIRONMENT "${MIYOV_BUDGET_ENV}")
    endif()
endif()

# Phase 6: the app features gallery (widget pack 2, a 5,000-row model with
# a filtered table, five languages, styles and accents, transitions) keeps
# the idle budgets: < 20 MB private, ~0% CPU, <= 1 wakeup/s and no timer or
# animation left; after using everything with the keyboard (animations,
# theme and language switches, filtering, the print preview, the
# inspector) < 30 MB private and idle again.
if(TARGET app_features_gallery)
    add_test(NAME run.app_features_gallery COMMAND app_features_gallery --frames 5)
    set_tests_properties(run.app_features_gallery PROPERTIES TIMEOUT 30 ENVIRONMENT "${MIYOV_TEST_ENV}")
    if(NOT MIYOV_ENABLE_SANITIZERS)
        if(TARGET bench_framework)
            add_test(NAME bench.startup.app_features
                     COMMAND bench_framework --startup $<TARGET_FILE:app_features_gallery> --startup)
            set_tests_properties(bench.startup.app_features PROPERTIES
                LABELS bench TIMEOUT 120 RUN_SERIAL TRUE ENVIRONMENT "${MIYOV_BUDGET_ENV}")
        endif()
        add_test(NAME budget.idle.app_features_gallery
                 COMMAND app_features_gallery --measure-idle ${MIYOV_IDLE_SECONDS})
        add_test(NAME budget.load.app_features_gallery
                 COMMAND app_features_gallery --measure-load ${MIYOV_IDLE_SECONDS})
        # 150 s: a measurement that saw mouse or keyboard input is taken again.
        set_tests_properties(budget.idle.app_features_gallery budget.load.app_features_gallery PROPERTIES
            TIMEOUT 150 RUN_SERIAL TRUE ENVIRONMENT "${MIYOV_BUDGET_ENV}")
    endif()
endif()

# Phase 5: the desktop demo (Framework mode) keeps the idle budgets with
# three windows open (main, an owned window, a pop-out) and a tray icon,
# after keyboard drags between windows and a pop-out/dock round trip:
# < 20 MB private, ~0% CPU, <= 1 wakeup/s across all threads. On Linux a
# second run puts the tray icon on a real (fake-host) StatusNotifierItem
# watcher on a private session bus, so the D-Bus connection is idle too.
if(TARGET desktop_demo)
    add_test(NAME run.desktop_demo COMMAND desktop_demo --frames 5 --no-tray)
    set_tests_properties(run.desktop_demo PROPERTIES TIMEOUT 30 ENVIRONMENT "${MIYOV_TEST_ENV}")
    if(NOT MIYOV_ENABLE_SANITIZERS)
        add_test(NAME budget.idle.desktop_demo
                 COMMAND desktop_demo --exercise --measure-idle ${MIYOV_IDLE_SECONDS})
        set_tests_properties(budget.idle.desktop_demo PROPERTIES
            TIMEOUT 150 RUN_SERIAL TRUE ENVIRONMENT "${MIYOV_BUDGET_ENV}")
        if(TARGET mock_desktop AND MIYOV_DBUS_RUN_SESSION)
            add_test(NAME budget.idle_tray.desktop_demo
                     COMMAND ${MIYOV_DBUS_RUN_SESSION}
                             --config-file=${CMAKE_CURRENT_SOURCE_DIR}/tools/dbus-session.conf -- sh
                             ${CMAKE_CURRENT_SOURCE_DIR}/tools/with_mock_desktop.sh $<TARGET_FILE:mock_desktop>
                             $<TARGET_FILE:desktop_demo> --exercise --require-tray
                             --measure-idle ${MIYOV_IDLE_SECONDS})
            set_tests_properties(budget.idle_tray.desktop_demo PROPERTIES
                TIMEOUT 150 RUN_SERIAL TRUE ENVIRONMENT "${MIYOV_BUDGET_ENV}")
        endif()
    endif()
endif()

# ---------------------------------------------------------------------------
# Native chrome tests: real OS windows driven by synthetic input (SendInput on
# Windows, XTest on X11). They move windows on the desktop, so they carry the
# "native" label and the default test presets exclude them. Run them with
#   ctest --preset windows-native     (Windows)
#   ctest --preset linux-native       (Linux: each test starts its own Xvfb
#                                      or headless Wayland compositor, so your
#                                      desktop is never touched)
# They exit 77 (skipped) when no display, Xvfb or compositor is available.
# ---------------------------------------------------------------------------
function(miyov_add_native_test name)
    cmake_parse_arguments(ARG "" "" "SOURCES;LIBS;ENV" ${ARGN})
    if(NOT TARGET ${name})
        add_executable(${name} ${ARG_SOURCES})
        target_link_libraries(${name} PRIVATE miyov-window miyov-render ${ARG_LIBS})
        target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/native")
        miyov_configure_target(${name})
    endif()
endfunction()

if(WIN32)
    miyov_add_native_test(test_chrome_win32 SOURCES native/test_chrome_win32.cpp LIBS user32 gdi32 dwmapi advapi32)
    add_test(NAME native.chrome.win32 COMMAND test_chrome_win32)
    set_tests_properties(native.chrome.win32 PROPERTIES
        LABELS native TIMEOUT 300 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
    # Phase 5: dialogs, tray, toasts, owned windows and OLE drag and drop
    # (SendInput, only onto the test's own windows and its "foreign app").
    miyov_add_native_test(test_desktop_win32 SOURCES native/test_desktop_win32.cpp
        LIBS user32 ole32 shell32 comctl32)
    add_test(NAME native.desktop.win32 COMMAND test_desktop_win32)
    set_tests_properties(native.desktop.win32 PROPERTIES
        LABELS native TIMEOUT 180 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
    # WM_CHAR and IMM32 compositions, posted to the test's own window only.
    miyov_add_native_test(test_text_input_win32 SOURCES native/test_text_input_win32.cpp LIBS user32 imm32)
    add_test(NAME native.text_input.win32 COMMAND test_text_input_win32)
    set_tests_properties(native.text_input.win32 PROPERTIES
        LABELS native TIMEOUT 120 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
    # The installed Microsoft Japanese IME and Microsoft Pinyin driven with
    # real key presses (only into the test's own foreground window). Skipped
    # where neither language is installed, as on CI runners.
    miyov_add_native_test(test_ime_keys_win32 SOURCES native/test_ime_keys_win32.cpp LIBS user32 imm32)
    add_test(NAME native.ime_keys.win32 COMMAND test_ime_keys_win32)
    set_tests_properties(native.ime_keys.win32 PROPERTIES
        LABELS native TIMEOUT 120 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
    # Framework mode: OS input event (SendInput, only into the test's own
    # foreground window) to presented frame, <= 16.7 ms.
    if(MIYOV_BUILD_FRAMEWORK)
        miyov_add_native_test(test_ui_latency SOURCES native/test_ui_latency.cpp LIBS miyov-ui user32)
        if(NOT MIYOV_ENABLE_SANITIZERS)
            target_compile_definitions(test_ui_latency PRIVATE
                $<$<CONFIG:Release,RelWithDebInfo,MinSizeRel>:MIYOV_BENCH_ENFORCE>)
        endif()
        add_test(NAME native.latency.win32 COMMAND test_ui_latency)
        set_tests_properties(native.latency.win32 PROPERTIES
            LABELS native TIMEOUT 120 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
    endif()
    # AccessKit -> UI Automation, read by a UIA client thread in the test.
    if(MIYOV_HAVE_ACCESSKIT)
        miyov_add_native_test(test_a11y_uia_win32 SOURCES native/test_a11y_uia_win32.cpp
            LIBS miyov-a11y user32 ole32 oleaut32 uuid)
        add_test(NAME native.a11y.uia.win32 COMMAND test_a11y_uia_win32)
        set_tests_properties(native.a11y.uia.win32 PROPERTIES
            LABELS native TIMEOUT 120 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
        # docs/checklists/phase-3.md steps 1-10 and 12 on the real widget
        # gallery: SendInput clicks, drags and keys, read back through UI
        # Automation, screen pixels and the gallery's process counters.
        if(TARGET widget_gallery)
            miyov_add_native_test(test_gallery_win32 SOURCES native/test_gallery_win32.cpp
                LIBS user32 gdi32 ole32 oleaut32 uuid psapi dwmapi advapi32)
            add_dependencies(test_gallery_win32 widget_gallery)
            add_test(NAME native.gallery.win32
                     COMMAND test_gallery_win32 $<TARGET_FILE:widget_gallery>)
            set_tests_properties(native.gallery.win32 PROPERTIES
                LABELS native TIMEOUT 240 RUN_SERIAL TRUE)
        endif()
        # docs/checklists/phase-4.md: the 12 pack widgets read and operated
        # the way Narrator does, through UI Automation and SendInput.
        if(TARGET widget_pack_gallery)
            miyov_add_native_test(test_pack_gallery_win32 SOURCES native/test_pack_gallery_win32.cpp
                LIBS user32 ole32 oleaut32 uuid psapi advapi32)
            add_dependencies(test_pack_gallery_win32 widget_pack_gallery)
            add_test(NAME native.pack.win32
                     COMMAND test_pack_gallery_win32 $<TARGET_FILE:widget_pack_gallery>)
            set_tests_properties(native.pack.win32 PROPERTIES
                LABELS native TIMEOUT 240 RUN_SERIAL TRUE)
        endif()
        # Phase 5: docs/checklists/phase-5.md on the real desktop_demo: the
        # system file dialogs, the TaskDialog, the tray icon in Explorer's
        # notification area and its menu, mouse drags into another app and
        # from it, the keyboard drag as Narrator reads it, owned windows and
        # the pop-out, through UI Automation and SendInput.
        if(TARGET desktop_demo)
            miyov_add_native_test(test_desktop_demo_win32 SOURCES native/test_desktop_demo_win32.cpp
                LIBS user32 gdi32 ole32 oleaut32 uuid shell32)
            add_dependencies(test_desktop_demo_win32 desktop_demo)
            add_test(NAME native.desktop_demo.win32
                     COMMAND test_desktop_demo_win32 $<TARGET_FILE:desktop_demo>)
            set_tests_properties(native.desktop_demo.win32 PROPERTIES
                LABELS native TIMEOUT 240 RUN_SERIAL TRUE)
        endif()
        # Phase 6: docs/checklists/phase-6.md on the real app_features_gallery:
        # the Windows accent color and Animation effects (both put back after),
        # the five languages, the print preview, the Windows print dialog and
        # Microsoft Print to PDF, the inspector, and what Narrator reads and
        # hears, through UI Automation, SendInput and screen pixels.
        if(TARGET app_features_gallery)
            miyov_add_native_test(test_features_win32 SOURCES native/test_features_win32.cpp
                LIBS user32 gdi32 ole32 oleaut32 uuid psapi advapi32)
            add_dependencies(test_features_win32 app_features_gallery)
            add_test(NAME native.features.win32
                     COMMAND test_features_win32 $<TARGET_FILE:app_features_gallery>)
            set_tests_properties(native.features.win32 PROPERTIES
                LABELS native TIMEOUT 300 RUN_SERIAL TRUE)
        endif()
        # Precise waits and frames at 120 Hz with a real window.
        if(TARGET test_frame_clock)
            add_test(NAME native.frame_clock.win32 COMMAND test_frame_clock)
            set_tests_properties(native.frame_clock.win32 PROPERTIES
                LABELS native TIMEOUT 120 RUN_SERIAL TRUE
                ENVIRONMENT "MIYOV_WINDOW_BACKEND=win32;MIYOV_RENDER_BACKEND=software")
        endif()
        # The text_editor example read from another process, like Narrator.
        if(TARGET text_editor)
            miyov_add_native_test(test_text_editor_uia_win32 SOURCES native/test_text_editor_uia_win32.cpp
                LIBS user32 ole32 oleaut32 uuid)
            add_dependencies(test_text_editor_uia_win32 text_editor)
            add_test(NAME native.editor.uia.win32
                     COMMAND test_text_editor_uia_win32 $<TARGET_FILE:text_editor>)
            set_tests_properties(native.editor.uia.win32 PROPERTIES
                LABELS native TIMEOUT 120 RUN_SERIAL TRUE)
            # Axe.Windows, the rules engine of Accessibility Insights FastPass
            # (needs the .NET SDK; the first run restores its NuGet package).
            find_program(MIYOV_DOTNET dotnet)
            if(MIYOV_DOTNET)
                # run_axe.cmake picks a .NET 8 SDK when installed and skips
                # (prints "SKIP  <reason>") where no SDK's compiler can run.
                add_test(NAME native.editor.axe.win32
                         COMMAND "${CMAKE_COMMAND}" "-DDOTNET=${MIYOV_DOTNET}"
                                 "-DPROJECT=${CMAKE_CURRENT_SOURCE_DIR}/tools/axe_scan/axe_scan.csproj"
                                 "-DEDITOR=$<TARGET_FILE:text_editor>"
                                 "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/axe"
                                 -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/axe_scan/run_axe.cmake")
                set_tests_properties(native.editor.axe.win32 PROPERTIES
                    LABELS native TIMEOUT 600 RUN_SERIAL TRUE SKIP_REGULAR_EXPRESSION "SKIP  ")
            endif()
        endif()
    endif()
elseif(MIYOV_HAVE_X11 AND X11_XTest_FOUND)
    miyov_add_native_test(test_chrome_x11 SOURCES native/test_chrome_x11.cpp)
    target_compile_definitions(test_chrome_x11 PRIVATE MIYOV_HAVE_X11)
    target_include_directories(test_chrome_x11 SYSTEM PRIVATE ${X11_INCLUDE_DIR})
    target_link_libraries(test_chrome_x11 PRIVATE ${X11_LIBRARIES} ${X11_XTest_LIB})
    # Each test starts its own private X server (Xvfb) through
    # native/x11_session.sh, so nothing is clicked or changed on the desktop
    # you are logged in to. "wm" runs openbox there (or MIYOV_TEST_X11_WM).
    set(x11_session "${CMAKE_CURRENT_SOURCE_DIR}/native/x11_session.sh")
    foreach(scale 1.0 1.5)
        add_test(NAME native.chrome.x11.scale${scale}
                 COMMAND sh "${x11_session}" wm $<TARGET_FILE:test_chrome_x11>)
        set_tests_properties(native.chrome.x11.scale${scale} PROPERTIES
            LABELS native TIMEOUT 300 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE
            ENVIRONMENT "MIYOV_WINDOW_BACKEND=x11;MIYOV_SCALE=${scale}")
    endforeach()
    # Phase 5: XDND between the app's windows, from and to another X client.
    miyov_add_native_test(test_dnd_x11 SOURCES native/test_dnd_x11.cpp)
    target_include_directories(test_dnd_x11 SYSTEM PRIVATE ${X11_INCLUDE_DIR})
    target_link_libraries(test_dnd_x11 PRIVATE ${X11_LIBRARIES} ${X11_XTest_LIB})
    add_test(NAME native.dnd.x11 COMMAND sh "${x11_session}" nowm $<TARGET_FILE:test_dnd_x11>)
    set_tests_properties(native.dnd.x11 PROPERTIES
        LABELS native TIMEOUT 120 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE
        ENVIRONMENT "MIYOV_WINDOW_BACKEND=x11")
    # Typed text, non-Latin keysyms and dead-key composition through XIM.
    miyov_add_native_test(test_text_input_x11 SOURCES native/test_text_input_x11.cpp)
    target_include_directories(test_text_input_x11 SYSTEM PRIVATE ${X11_INCLUDE_DIR})
    target_link_libraries(test_text_input_x11 PRIVATE ${X11_LIBRARIES} ${X11_XTest_LIB})
    add_test(NAME native.text_input.x11
             COMMAND sh "${x11_session}" nowm $<TARGET_FILE:test_text_input_x11>)
    # Real CJK composition: a private ibus-daemon (libpinyin) over XIM.
    add_test(NAME native.ime.ibus.x11
             COMMAND sh "${x11_session}" nowm sh "${CMAKE_CURRENT_SOURCE_DIR}/native/ibus_session.sh"
                     $<TARGET_FILE:test_text_input_x11> --ibus)
    # The same Pinyin steps through a private Fcitx 5 (fcitx5-chinese-addons).
    add_test(NAME native.ime.fcitx5.x11
             COMMAND sh "${x11_session}" nowm sh "${CMAKE_CURRENT_SOURCE_DIR}/native/fcitx5_session.sh"
                     $<TARGET_FILE:test_text_input_x11> --fcitx)
    set_tests_properties(native.ime.fcitx5.x11 PROPERTIES
        LABELS native TIMEOUT 120 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
    set_tests_properties(native.text_input.x11 native.ime.ibus.x11 PROPERTIES
        LABELS native TIMEOUT 120 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
    # Live scale changes through Xft.dpi and XSETTINGS (no MIYOV_SCALE), with
    # a window manager and with none (the backend's own move/resize).
    foreach(mode wm nowm)
        add_test(NAME native.chrome.x11.scale_change.${mode}
                 COMMAND sh "${x11_session}" ${mode} $<TARGET_FILE:test_chrome_x11> --scale-change)
        set_tests_properties(native.chrome.x11.scale_change.${mode} PROPERTIES
            LABELS native TIMEOUT 300 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE
            ENVIRONMENT "MIYOV_WINDOW_BACKEND=x11")
    endforeach()
    # AccessKit -> AT-SPI read by pyatspi, on a private D-Bus/AT-SPI bus.
    # The window is moved and every extent must be where it is drawn on
    # screen: at scale 1 and 1.5, borderless with no window manager, and
    # decorated (reparented into an openbox frame).
    miyov_add_native_test(test_a11y_atspi SOURCES native/test_a11y_atspi.cpp LIBS miyov-a11y)
    target_link_libraries(test_a11y_atspi PRIVATE ${X11_LIBRARIES})
    foreach(scale 1.0 1.5)
        add_test(NAME native.a11y.atspi.x11.scale${scale}
                 COMMAND sh "${x11_session}" nowm sh "${CMAKE_CURRENT_SOURCE_DIR}/native/atspi_session.sh"
                         $<TARGET_FILE:test_a11y_atspi> "${CMAKE_CURRENT_SOURCE_DIR}/native/atspi_check.py")
        add_test(NAME native.a11y.atspi.x11.wm.scale${scale}
                 COMMAND sh "${x11_session}" wm sh "${CMAKE_CURRENT_SOURCE_DIR}/native/atspi_session.sh"
                         $<TARGET_FILE:test_a11y_atspi> "${CMAKE_CURRENT_SOURCE_DIR}/native/atspi_check.py"
                         --decorated)
        set_tests_properties(native.a11y.atspi.x11.scale${scale} native.a11y.atspi.x11.wm.scale${scale} PROPERTIES
            LABELS native TIMEOUT 150 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE ENVIRONMENT "MIYOV_SCALE=${scale}")
    endforeach()
    # The real text_editor read like Orca reads it (window, buttons, the
    # document's Text interface, actions), its idle CPU and wakeups with the
    # client connected, and Close. Same private X server and AT-SPI bus.
    if(TARGET text_editor)
        # Moved on screen at scale 1 and 1.5: "Clear" must stay where drawn.
        foreach(scale 1.0 1.5)
            add_test(NAME native.editor.atspi.x11.scale${scale}
                     COMMAND sh "${x11_session}" nowm sh "${CMAKE_CURRENT_SOURCE_DIR}/native/atspi_session.sh"
                             sh "${CMAKE_CURRENT_SOURCE_DIR}/native/editor_atspi.sh" $<TARGET_FILE:text_editor>
                             "${CMAKE_CURRENT_SOURCE_DIR}/native/editor_atspi_check.py")
            set_tests_properties(native.editor.atspi.x11.scale${scale} PROPERTIES
                LABELS native TIMEOUT 120 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE ENVIRONMENT "MIYOV_SCALE=${scale}")
        endforeach()
    endif()
    # Framework mode: OS input event (XTest) to presented frame, <= 16.7 ms.
    if(MIYOV_BUILD_FRAMEWORK)
        miyov_add_native_test(test_ui_latency SOURCES native/test_ui_latency.cpp LIBS miyov-ui)
        target_include_directories(test_ui_latency SYSTEM PRIVATE ${X11_INCLUDE_DIR})
        target_link_libraries(test_ui_latency PRIVATE ${X11_LIBRARIES} ${X11_XTest_LIB})
        if(NOT MIYOV_ENABLE_SANITIZERS)
            target_compile_definitions(test_ui_latency PRIVATE
                $<$<CONFIG:Release,RelWithDebInfo,MinSizeRel>:MIYOV_BENCH_ENFORCE>)
        endif()
        add_test(NAME native.latency.x11 COMMAND sh "${x11_session}" nowm $<TARGET_FILE:test_ui_latency>)
        set_tests_properties(native.latency.x11 PROPERTIES
            LABELS native TIMEOUT 120 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
    endif()
    # Framework mode: the widget gallery's 12 widgets as Orca reads them
    # (roles, names, states, actions, focus, modal, popups) and Close.
    if(TARGET widget_gallery)
        add_test(NAME native.gallery.atspi.x11
                 COMMAND sh "${x11_session}" nowm sh "${CMAKE_CURRENT_SOURCE_DIR}/native/atspi_session.sh"
                         sh "${CMAKE_CURRENT_SOURCE_DIR}/native/gallery_atspi.sh" $<TARGET_FILE:widget_gallery>
                         "${CMAKE_CURRENT_SOURCE_DIR}/native/gallery_atspi_check.py")
        set_tests_properties(native.gallery.atspi.x11 PROPERTIES
            LABELS native TIMEOUT 150 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
        # docs/checklists/phase-3.md steps 1-12, driven like a person would:
        # XTest clicks, drags and key presses on the real gallery under a
        # window manager, checked through AT-SPI, screen pixels and /proc.
        add_test(NAME native.gallery.checklist.x11
                 COMMAND sh "${x11_session}" wm sh "${CMAKE_CURRENT_SOURCE_DIR}/native/atspi_session.sh"
                         sh "${CMAKE_CURRENT_SOURCE_DIR}/native/gallery_atspi.sh" $<TARGET_FILE:widget_gallery>
                         "${CMAKE_CURRENT_SOURCE_DIR}/native/gallery_checklist_x11.py")
        # Step 6 with real Pinyin: a private ibus-daemon (libpinyin) types 你好.
        add_test(NAME native.gallery.pinyin.x11
                 COMMAND sh "${x11_session}" wm sh "${CMAKE_CURRENT_SOURCE_DIR}/native/ibus_session.sh"
                         sh "${CMAKE_CURRENT_SOURCE_DIR}/native/atspi_session.sh"
                         sh "${CMAKE_CURRENT_SOURCE_DIR}/native/gallery_atspi.sh" $<TARGET_FILE:widget_gallery>
                         "${CMAKE_CURRENT_SOURCE_DIR}/native/gallery_checklist_x11.py" --pinyin)
        set_tests_properties(native.gallery.checklist.x11 native.gallery.pinyin.x11 PROPERTIES
            LABELS native TIMEOUT 300 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
    endif()
    # Phase 4: the 12 pack widgets read and operated like Orca does, with
    # real key presses and clicks (XTest), then the idle budget with the
    # screen reader client connected (docs/checklists/phase-4.md).
    if(TARGET widget_pack_gallery)
        add_test(NAME native.pack.x11
                 COMMAND sh "${x11_session}" nowm sh "${CMAKE_CURRENT_SOURCE_DIR}/native/atspi_session.sh"
                         sh "${CMAKE_CURRENT_SOURCE_DIR}/native/gallery_atspi.sh" $<TARGET_FILE:widget_pack_gallery>
                         "${CMAKE_CURRENT_SOURCE_DIR}/native/pack_check_x11.py")
        set_tests_properties(native.pack.x11 PROPERTIES
            LABELS native TIMEOUT 300 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
    endif()
    # Phase 6: docs/checklists/phase-6.md on the real app_features_gallery:
    # the desktop's accent color and "reduce animation" (mock Settings
    # portal), the five languages, the print preview and the system print
    # dialog (mock Print portal, a fake CUPS printer), the inspector, and
    # what Orca reads and hears, with XTest input and screen pixels.
    if(TARGET app_features_gallery AND TARGET mock_desktop)
        add_test(NAME native.features.x11
                 COMMAND sh "${x11_session}" wm sh "${CMAKE_CURRENT_SOURCE_DIR}/native/atspi_session.sh"
                         sh "${CMAKE_CURRENT_SOURCE_DIR}/tools/with_mock_desktop.sh" $<TARGET_FILE:mock_desktop>
                         sh "${CMAKE_CURRENT_SOURCE_DIR}/native/features_x11.sh" $<TARGET_FILE:app_features_gallery>
                         "${CMAKE_CURRENT_SOURCE_DIR}/native/features_check_x11.py")
        set_tests_properties(native.features.x11 PROPERTIES
            LABELS native TIMEOUT 300 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
    endif()
    # Phase 5: the desktop demo used like a person would (docs/checklists/
    # phase-5.md): owned windows and the pop-out, keyboard drags with the
    # screen reader focus, pointer drags in the app and to and from gedit,
    # zenity's message box and file dialogs.
    if(TARGET desktop_demo)
        add_test(NAME native.desktop_demo.x11
                 COMMAND sh "${x11_session}" wm sh "${CMAKE_CURRENT_SOURCE_DIR}/native/atspi_session.sh"
                         sh "${CMAKE_CURRENT_SOURCE_DIR}/native/desktop_demo_x11.sh" $<TARGET_FILE:desktop_demo>
                         "${CMAKE_CURRENT_SOURCE_DIR}/native/desktop_demo_x11.py")
        set_tests_properties(native.desktop_demo.x11 PROPERTIES
            LABELS native TIMEOUT 300 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
    endif()
endif()

# Wayland: test_chrome_wayland under a headless compositor started by
# native/wayland_session.sh (sway: two outputs at 1 and 1.5, live scale
# change, input, screenshots; weston: no xdg-decoration, integer scales).
# Skipped (77) when sway/grim or weston are not installed.
if(MIYOV_HAVE_WAYLAND AND NOT WIN32)
    # Test-only wlroots protocols (MIT): virtual pointer/keyboard, input method.
    set(vp_gen "${CMAKE_CURRENT_BINARY_DIR}/native-protocols")
    file(MAKE_DIRECTORY "${vp_gen}")
    foreach(proto wlr-virtual-pointer-unstable-v1 virtual-keyboard-unstable-v1 input-method-unstable-v2)
        set(xml "${CMAKE_CURRENT_SOURCE_DIR}/native/protocols/${proto}.xml")
        add_custom_command(OUTPUT "${vp_gen}/${proto}-client-protocol.h"
            COMMAND "${MIYOV_WAYLAND_SCANNER_BIN}" client-header "${xml}" "${vp_gen}/${proto}-client-protocol.h"
            DEPENDS "${xml}" VERBATIM)
        add_custom_command(OUTPUT "${vp_gen}/${proto}-protocol.c"
            COMMAND "${MIYOV_WAYLAND_SCANNER_BIN}" private-code "${xml}" "${vp_gen}/${proto}-protocol.c"
            DEPENDS "${xml}" VERBATIM)
        set_source_files_properties("${vp_gen}/${proto}-protocol.c" PROPERTIES COMPILE_OPTIONS "-w")
        set(${proto}_src "${vp_gen}/${proto}-client-protocol.h" "${vp_gen}/${proto}-protocol.c")
    endforeach()
    miyov_add_native_test(test_chrome_wayland SOURCES native/test_chrome_wayland.cpp
        ${wlr-virtual-pointer-unstable-v1_src})
    target_include_directories(test_chrome_wayland SYSTEM PRIVATE "${vp_gen}")
    miyov_link_system(test_chrome_wayland miyov_wayland_client)
    set(wl_session "${CMAKE_CURRENT_SOURCE_DIR}/native/wayland_session.sh")
    add_test(NAME native.chrome.wayland.sway COMMAND sh "${wl_session}" sway $<TARGET_FILE:test_chrome_wayland>)
    foreach(scale 1 2)
        add_test(NAME native.chrome.wayland.weston.scale${scale}
                 COMMAND sh "${wl_session}" weston ${scale} $<TARGET_FILE:test_chrome_wayland>)
    endforeach()
    set_tests_properties(native.chrome.wayland.sway native.chrome.wayland.weston.scale1
                         native.chrome.wayland.weston.scale2 PROPERTIES
        LABELS native TIMEOUT 240 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)

    # Phase 5: wl_data_device drag and drop between the app's windows and
    # with another process (the same test run with --peer), and owned windows.
    miyov_add_native_test(test_dnd_wayland SOURCES native/test_dnd_wayland.cpp
        ${wlr-virtual-pointer-unstable-v1_src})
    target_include_directories(test_dnd_wayland SYSTEM PRIVATE "${vp_gen}")
    miyov_link_system(test_dnd_wayland miyov_wayland_client)
    add_test(NAME native.dnd.wayland.sway COMMAND sh "${wl_session}" sway $<TARGET_FILE:test_dnd_wayland>)
    set_tests_properties(native.dnd.wayland.sway PROPERTIES
        LABELS native TIMEOUT 120 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)

    # Phase 5: the desktop demo's tray icon in a real waybar tray and its
    # notifications in a real mako, under a private headless sway; clicks
    # come from a long-lived virtual pointer (vpointer_wayland).
    miyov_add_native_test(vpointer_wayland SOURCES native/vpointer_wayland.cpp
        ${wlr-virtual-pointer-unstable-v1_src})
    target_include_directories(vpointer_wayland SYSTEM PRIVATE "${vp_gen}")
    miyov_link_system(vpointer_wayland miyov_wayland_client)
    if(TARGET desktop_demo)
        add_test(NAME native.desktop_demo.sway
                 COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/native/atspi_session.sh"
                         sh "${CMAKE_CURRENT_SOURCE_DIR}/native/desktop_demo_sway.sh" $<TARGET_FILE:desktop_demo>
                         "${CMAKE_CURRENT_SOURCE_DIR}/native/desktop_demo_sway.py" $<TARGET_FILE:vpointer_wayland>)
        set_tests_properties(native.desktop_demo.sway PROPERTIES
            LABELS native TIMEOUT 180 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
    endif()

    # Typed text (xkbcommon), key repeat and text-input-v3 IME under sway,
    # with a virtual keyboard and a stand-in input method.
    if(MIYOV_HAVE_XKBCOMMON)
        miyov_add_native_test(test_text_input_wayland SOURCES native/test_text_input_wayland.cpp
            ${virtual-keyboard-unstable-v1_src} ${input-method-unstable-v2_src})
        target_include_directories(test_text_input_wayland SYSTEM PRIVATE "${vp_gen}")
        miyov_link_system(test_text_input_wayland miyov_wayland_client)
        miyov_link_system(test_text_input_wayland miyov_xkbcommon)
        add_test(NAME native.text_input.wayland.sway
                 COMMAND sh "${wl_session}" sway $<TARGET_FILE:test_text_input_wayland>)
        set_tests_properties(native.text_input.wayland.sway PROPERTIES
            LABELS native TIMEOUT 120 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
        # Fcitx 5 as the real Wayland input method (input-method-v2) of sway.
        add_test(NAME native.ime.fcitx5.wayland.sway
                 COMMAND sh "${wl_session}" sway sh "${CMAKE_CURRENT_SOURCE_DIR}/native/fcitx5_session.sh"
                         $<TARGET_FILE:test_text_input_wayland> --fcitx)
        set_tests_properties(native.ime.fcitx5.wayland.sway PROPERTIES
            LABELS native TIMEOUT 120 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
    endif()
endif()
