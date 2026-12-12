# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# Script mode: strips a copy of BINARY and fails if it exceeds MAX_BYTES.
#
#   cmake -DBINARY=<path> -DMAX_BYTES=<n> [-DSTRIP=<strip tool>] [-DOUT=<path>]
#         -P CheckBinarySize.cmake
#
# On MSVC there is no strip tool: Release binaries keep debug info in a
# separate .pdb, so the .exe is measured as-is.

cmake_minimum_required(VERSION 3.21)

if(NOT DEFINED BINARY OR NOT EXISTS "${BINARY}")
    message(FATAL_ERROR "CheckBinarySize: BINARY not found: '${BINARY}'")
endif()
if(NOT DEFINED MAX_BYTES)
    set(MAX_BYTES 5000000)
endif()
if(NOT DEFINED OUT OR OUT STREQUAL "")
    set(OUT "${BINARY}.stripped")
endif()

file(COPY_FILE "${BINARY}" "${OUT}")

if(DEFINED STRIP AND NOT STRIP STREQUAL "" AND EXISTS "${STRIP}")
    execute_process(COMMAND "${STRIP}" --strip-all "${OUT}"
        RESULT_VARIABLE strip_result
        ERROR_VARIABLE strip_error)
    if(NOT strip_result EQUAL 0)
        # macOS strip has no --strip-all; fall back to its default (all symbols).
        execute_process(COMMAND "${STRIP}" "${OUT}" RESULT_VARIABLE strip_result)
        if(NOT strip_result EQUAL 0)
            message(FATAL_ERROR "CheckBinarySize: strip failed: ${strip_error}")
        endif()
    endif()
    set(mode "stripped")
else()
    set(mode "unstripped (no strip tool)")
endif()

file(SIZE "${OUT}" size)
math(EXPR size_kib "${size} / 1024")
math(EXPR max_kib "${MAX_BYTES} / 1024")
get_filename_component(name "${BINARY}" NAME)

if(size GREATER MAX_BYTES)
    message(FATAL_ERROR
        "Binary size gate FAILED: ${name} is ${size} bytes (${size_kib} KiB, ${mode}); "
        "ceiling is ${MAX_BYTES} bytes (${max_kib} KiB).")
endif()
message(STATUS
    "Binary size gate passed: ${name} is ${size} bytes (${size_kib} KiB, ${mode}); "
    "ceiling ${MAX_BYTES} bytes.")
