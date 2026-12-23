# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# Script mode: enforces that Layer 2 (src/framework) uses only the public C11
# ABI. Fails on quoted includes, relative paths, src/ paths or *_impl headers.
#
#   cmake -DFRAMEWORK_DIR=<src/framework> -P CheckLayering.cmake

cmake_minimum_required(VERSION 3.21)

if(NOT IS_DIRECTORY "${FRAMEWORK_DIR}")
    message(FATAL_ERROR "CheckLayering: FRAMEWORK_DIR not found: '${FRAMEWORK_DIR}'")
endif()

file(GLOB_RECURSE sources
    "${FRAMEWORK_DIR}/*.c" "${FRAMEWORK_DIR}/*.cpp" "${FRAMEWORK_DIR}/*.h" "${FRAMEWORK_DIR}/*.hpp")

set(violations "")
foreach(src IN LISTS sources)
    file(STRINGS "${src}" includes REGEX "^[ \t]*#[ \t]*include")
    foreach(line IN LISTS includes)
        if(line MATCHES "#[ \t]*include[ \t]*\""
           OR line MATCHES "\\.\\./"
           OR line MATCHES "src/"
           OR line MATCHES "_impl")
            string(APPEND violations "\n  ${src}: ${line}")
        endif()
    endforeach()
endforeach()

if(violations)
    message(FATAL_ERROR
        "Layering violation: src/framework may include only <miyov/*.h> public headers, "
        "<miyov_abi.hpp> (built on those alone) "
        "and standard headers:${violations}")
endif()
list(LENGTH sources n)
message(STATUS "Layering check passed (${n} framework files use only public headers).")
