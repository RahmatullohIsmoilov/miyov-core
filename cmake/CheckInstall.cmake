# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# Script mode: installs a build into WORK_DIR and builds and runs tests/consumer
# against it, the way a separate project would. SHARED: also with a plugin.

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
    "-DCMAKE_C_COMPILER=${C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}" "-DWITH_PLUGIN=${SHARED}")
run("${CMAKE_COMMAND}" --build "${WORK_DIR}/build")
set(plugin "")
set(ENV{MIYOV_WINDOW_BACKEND} headless)
if(WIN32)
    set(ENV{PATH} "${WORK_DIR}/prefix/bin;$ENV{PATH}")
    if(SHARED)
        set(plugin "${WORK_DIR}/build/plugin.dll")
    endif()
    run("${WORK_DIR}/build/consumer.exe" ${plugin})
else()
    if(SHARED)
        set(plugin "${WORK_DIR}/build/plugin.so")
    endif()
    run("${WORK_DIR}/build/consumer" ${plugin})
endif()
