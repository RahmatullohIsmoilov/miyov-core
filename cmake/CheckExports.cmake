# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# Script mode: a shared MiyovUI module may export only mv_* functions.
#
#   cmake -DLIBRARY=<.so/.dll> -DTOOL=<nm or dumpbin> -P CheckExports.cmake

cmake_minimum_required(VERSION 3.21)

if(LIBRARY MATCHES "\\.dll$")
    execute_process(COMMAND "${TOOL}" /nologo /exports "${LIBRARY}"
        OUTPUT_VARIABLE table RESULT_VARIABLE rc)
    # "  ordinal hint RVA name [= internal name]"
    string(REGEX MATCHALL "\n +[0-9]+ +[0-9A-F]+ +[0-9A-F]+ [^ \r\n]+" lines "${table}")
else()
    execute_process(COMMAND "${TOOL}" -D --defined-only "${LIBRARY}"
        OUTPUT_VARIABLE table RESULT_VARIABLE rc)
    string(REGEX MATCHALL "[0-9a-f]+ [A-Za-z] [^\n]+" lines "${table}")
endif()
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "CheckExports: ${TOOL} failed on ${LIBRARY}")
endif()

set(count 0)
set(foreign "")
foreach(line IN LISTS lines)
    string(REGEX REPLACE "^.* " "" name "${line}")
    if(name MATCHES "^mv_")
        math(EXPR count "${count} + 1")
    else()
        string(APPEND foreign "\n  ${name}")
    endif()
endforeach()
if(foreign)
    message(FATAL_ERROR "${LIBRARY} exports symbols that are not public API:${foreign}")
endif()
if(count EQUAL 0)
    message(FATAL_ERROR "${LIBRARY} exports no mv_* function")
endif()
message(STATUS "${LIBRARY}: ${count} mv_* functions exported, nothing else.")
