# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# Script mode: installs a shared build into WORK_DIR and builds and runs
# tests/consumer against it, the way a separate project would.

cmake_minimum_required(VERSION 3.21)

function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "CheckInstall: failed (${rc}): ${ARGN}")
    endif()
endfunction()

file(REMOVE_RECURSE "${WORK_DIR}")
run("${CMAKE_COMMAND}" --install "${BUILD_DIR}" --prefix "${WORK_DIR}/prefix")
run("${CMAKE_COMMAND}" -S "${SOURCE_DIR}" -B "${WORK_DIR}/build" -G "${GENERATOR}"
    "-DCMAKE_PREFIX_PATH=${WORK_DIR}/prefix" "-DCMAKE_BUILD_TYPE=${BUILD_TYPE}"
    "-DCMAKE_C_COMPILER=${C_COMPILER}")
run("${CMAKE_COMMAND}" --build "${WORK_DIR}/build")
if(WIN32)
    set(ENV{PATH} "${WORK_DIR}/prefix/bin;$ENV{PATH}")
    run("${WORK_DIR}/build/consumer.exe" "${WORK_DIR}/build/plugin.dll")
else()
    run("${WORK_DIR}/build/consumer" "${WORK_DIR}/build/plugin.so")
endif()
