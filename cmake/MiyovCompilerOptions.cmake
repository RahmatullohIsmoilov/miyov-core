# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# Warning policy and sanitizer wiring shared by every MiyovUI target.

include_guard(GLOBAL)

# miyov_configure_target(<target>)
#   GCC/Clang: -Wall -Wextra -Wpedantic -Wshadow (+ -Werror)
#   MSVC/clang-cl: /W4 /permissive- (+ /WX)
function(miyov_configure_target target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
        if(MIYOV_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow
            $<$<COMPILE_LANGUAGE:CXX>:-Wnon-virtual-dtor -Wold-style-cast>
            $<$<COMPILE_LANGUAGE:C>:-Wstrict-prototypes -Wmissing-prototypes>)
        if(MIYOV_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

# miyov_setup_size()
#   GCC/Clang: one section per function, so the linker drops the ones nobody
#   calls (MSVC does both in Release builds by itself). Directory-wide, for
#   the third-party code above all. Not in Debug builds, whose links would
#   take much more memory.
macro(miyov_setup_size)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
        add_compile_options($<$<NOT:$<CONFIG:Debug>>:-ffunction-sections>
                            $<$<NOT:$<CONFIG:Debug>>:-fdata-sections>)
        if(NOT APPLE)
            add_link_options("$<$<NOT:$<CONFIG:Debug>>:LINKER:--gc-sections>")
        endif()
    endif()
endmacro()

# miyov_prefer_size(<target>)
#   Release builds of this target favor size over speed: code that runs once
#   per event or that caches its results, not per-pixel or per-glyph loops.
function(miyov_prefer_size target)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
        target_compile_options(${target} PRIVATE $<$<CONFIG:Release>:-Os>)
    elseif(MSVC)
        target_compile_options(${target} PRIVATE $<$<CONFIG:Release>:/O1>)
    endif()
endfunction()

# miyov_export_only_api(<target>)
#   A shared module exports the public mv_* functions and nothing else: not
#   the symbols of the static libraries linked into it (FreeType, HarfBuzz,
#   AccessKit...), which would clash with an app's own copies. On Windows
#   __declspec(dllexport) already does this.
function(miyov_export_only_api target)
    if(BUILD_SHARED_LIBS AND UNIX AND NOT APPLE)
        set(script "${PROJECT_SOURCE_DIR}/cmake/exports.map")
        target_link_options(${target} PRIVATE "LINKER:--version-script=${script}")
        set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${script}")
    endif()
endfunction()

# miyov_setup_sanitizers()
#   Applies directory-wide so every library, test and example in this build is
#   instrumented consistently (mixing instrumented and plain objects produces
#   false positives with container overflow checks).
#
#   GCC / Clang : -fsanitize=address,undefined (LeakSanitizer is part of ASan
#                 on Linux), no recovery, so any finding fails the test.
#   MSVC        : /fsanitize=address. MSVC ships no UndefinedBehaviorSanitizer;
#                 UBSan coverage comes from the GCC and Clang CI jobs.
macro(miyov_setup_sanitizers)
    if(MIYOV_ENABLE_SANITIZERS)
        if(MSVC)
            add_compile_options(/fsanitize=address /Zi /FS)
            add_link_options(/INCREMENTAL:NO /DEBUG)
            # /RTC* run-time checks are incompatible with /fsanitize=address.
            foreach(lang C CXX)
                foreach(cfg DEBUG RELWITHDEBINFO)
                    string(REGEX REPLACE "/RTC[1csu]+" "" CMAKE_${lang}_FLAGS_${cfg}
                           "${CMAKE_${lang}_FLAGS_${cfg}}")
                endforeach()
            endforeach()
            message(STATUS "MiyovUI sanitizers: AddressSanitizer (MSVC has no UBSan)")
        elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
            set(_mv_san_flags
                -fsanitize=address,undefined
                -fno-sanitize-recover=all
                -fno-omit-frame-pointer
                -g)
            add_compile_options(${_mv_san_flags})
            add_link_options(-fsanitize=address,undefined)
            message(STATUS "MiyovUI sanitizers: AddressSanitizer + UndefinedBehaviorSanitizer")
        else()
            message(FATAL_ERROR "MIYOV_ENABLE_SANITIZERS: unsupported compiler ${CMAKE_CXX_COMPILER_ID}")
        endif()
    endif()
endmacro()
