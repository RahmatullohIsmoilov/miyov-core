# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# Builds and runs axe_scan for the native.editor.axe.win32 test:
#   cmake -DDOTNET=<dotnet> -DPROJECT=<axe_scan.csproj> -DEDITOR=<text_editor.exe>
#         -DWORK=<build dir> -P run_axe.cmake
#
# The SDK is chosen here, not by whatever is newest: a .NET 8 SDK when one
# is installed (the project targets net8.0), otherwise the newest one. The
# choice goes into a global.json in WORK, the directory dotnet runs in, so
# the source tree is not touched.
#
# Prints "SKIP  <reason>" (ctest: skipped, via SKIP_REGULAR_EXPRESSION) when the scan cannot run on
# this machine: no .NET SDK, or an SDK whose own compiler cannot start
# here. .NET 9 and later enable CET shadow stacks, and on Windows builds
# without the 2023 CET fixes (for example Windows 11 21H2, build 22000,
# without updates) the compiler stops with "Your Windows doesn't fully
# support CET". Anything else that goes wrong fails the test.

cmake_minimum_required(VERSION 3.21)

foreach(var DOTNET PROJECT EDITOR WORK)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "run_axe.cmake: -D${var}=... is required")
    endif()
endforeach()

# cmake -P has no exit code of its choice before CMake 3.29: report and stop.
function(skip)
    string(CONCAT reason ${ARGN})
    message("SKIP  ${reason}")
    message(FATAL_ERROR "skipped")
endfunction()

function(fail)
    string(CONCAT reason ${ARGN})
    message(FATAL_ERROR "FAIL  ${reason}")
endfunction()

set(ENV{DOTNET_CLI_TELEMETRY_OPTOUT} 1)
set(ENV{DOTNET_NOLOGO} 1)
set(ENV{DOTNET_SKIP_FIRST_TIME_EXPERIENCE} 1)
file(MAKE_DIRECTORY "${WORK}")
file(REMOVE "${WORK}/global.json")

# "8.0.404 [C:\Program Files\dotnet\sdk]" per line.
execute_process(COMMAND "${DOTNET}" --list-sdks
                WORKING_DIRECTORY "${WORK}"
                OUTPUT_VARIABLE sdk_list ERROR_QUIET RESULT_VARIABLE rc)
string(REGEX MATCHALL "[0-9]+\\.[0-9]+\\.[0-9]+[^ \r\n]*" sdks "${sdk_list}")
if(NOT rc EQUAL 0 OR NOT sdks)
    skip("no .NET SDK found by ${DOTNET} (install the .NET 8 SDK: winget install Microsoft.DotNet.SDK.8)")
endif()

set(best_8 "")
set(best_any "")
foreach(v IN LISTS sdks)
    if(v MATCHES "-") # previews
        continue()
    endif()
    if(v MATCHES "^8\\." AND (best_8 STREQUAL "" OR v VERSION_GREATER best_8))
        set(best_8 "${v}")
    endif()
    if(best_any STREQUAL "" OR v VERSION_GREATER best_any)
        set(best_any "${v}")
    endif()
endforeach()
if(best_8)
    set(sdk "${best_8}")
elseif(best_any)
    set(sdk "${best_any}")
else()
    list(GET sdks -1 sdk)
endif()
file(WRITE "${WORK}/global.json"
     "{ \"sdk\": { \"version\": \"${sdk}\", \"rollForward\": \"disable\", \"allowPrerelease\": true } }\n")
message("NOTE  .NET SDK ${sdk} (installed: ${sdks})")

set(out "${WORK}/bin")
execute_process(COMMAND "${DOTNET}" build "${PROJECT}" -c Release -o "${out}" -nologo
                WORKING_DIRECTORY "${WORK}"
                OUTPUT_VARIABLE build_out ERROR_VARIABLE build_out RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    if(build_out MATCHES "fully support CET")
        if(best_8)
            set(hint "install all Windows updates (Windows Update)")
        else()
            set(hint "install the .NET 8 SDK (winget install Microsoft.DotNet.SDK.8), which does not need CET, or all Windows updates")
        endif()
        skip("the .NET ${sdk} compiler cannot start on this Windows: \"Your Windows doesn't fully support CET\" "
             "(.NET 9 and later need the 2023 CET fixes). To run the scan, ${hint}")
    endif()
    message("${build_out}")
    fail("dotnet build of axe_scan failed (exit ${rc}) with SDK ${sdk}")
endif()

find_program(scan NAMES axe_scan PATHS "${out}" NO_DEFAULT_PATH)
if(scan)
    set(run "${scan}")
else()
    set(run "${DOTNET}" "${out}/axe_scan.dll")
endif()
execute_process(COMMAND ${run} "${EDITOR}" "${WORK}/results"
                WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    fail("axe_scan reported errors or could not scan (exit ${rc})")
endif()
