# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# Warning policy and sanitizer wiring shared by every VexelUI target.

include_guard(GLOBAL)

# vexel_configure_target(<target>)
#   GCC/Clang: -Wall -Wextra -Wpedantic -Wshadow (+ -Werror)
#   MSVC/clang-cl: /W4 /permissive- (+ /WX)
function(vexel_configure_target target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
        if(VEXEL_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow
            $<$<COMPILE_LANGUAGE:CXX>:-Wnon-virtual-dtor -Wold-style-cast>
            $<$<COMPILE_LANGUAGE:C>:-Wstrict-prototypes -Wmissing-prototypes>)
        if(VEXEL_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

# vexel_setup_sanitizers()
#   Applies directory-wide so every library, test and example in this build is
#   instrumented consistently (mixing instrumented and plain objects produces
#   false positives with container overflow checks).
#
#   GCC / Clang : -fsanitize=address,undefined (LeakSanitizer is part of ASan
#                 on Linux), no recovery, so any finding fails the test.
#   MSVC        : /fsanitize=address. MSVC ships no UndefinedBehaviorSanitizer;
#                 UBSan coverage comes from the GCC and Clang CI jobs.
macro(vexel_setup_sanitizers)
    if(VEXEL_ENABLE_SANITIZERS)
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
            message(STATUS "VexelUI sanitizers: AddressSanitizer (MSVC has no UBSan)")
        elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
            set(_vx_san_flags
                -fsanitize=address,undefined
                -fno-sanitize-recover=all
                -fno-omit-frame-pointer
                -g)
            add_compile_options(${_vx_san_flags})
            add_link_options(-fsanitize=address,undefined)
            message(STATUS "VexelUI sanitizers: AddressSanitizer + UndefinedBehaviorSanitizer")
        else()
            message(FATAL_ERROR "VEXEL_ENABLE_SANITIZERS: unsupported compiler ${CMAKE_CXX_COMPILER_ID}")
        endif()
    endif()
endmacro()
