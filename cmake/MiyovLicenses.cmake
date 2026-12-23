# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# miyov_third_party_licenses(<file>)
#   Writes the license texts of the third-party code linked into this build
#   into one file. Most of these licenses ask for their text to go with
#   binaries, so wheels and installed libraries carry it.

include_guard(GLOBAL)

function(miyov_third_party_licenses out)
    set(text "MiyovUI contains the third-party software below, each part under its own license.\n")
    # name | FetchContent name | license files, relative to its source folder
    foreach(entry IN ITEMS
            "Blend2D|blend2d|LICENSE.md"
            "FreeType|miyov_freetype|docs/FTL.TXT"
            "HarfBuzz|miyov_harfbuzz|COPYING"
            "SheenBidi|miyov_sheenbidi|LICENSE"
            "libunibreak|miyov_libunibreak|LICENCE"
            "libpng|miyov_libpng|LICENSE"
            "zlib|miyov_zlib|LICENSE"
            "AccessKit|miyov_accesskit|LICENSE-MIT,LICENSE.chromium")
        string(REPLACE "|" ";" entry "${entry}")
        list(GET entry 0 name)
        list(GET entry 1 dep)
        list(GET entry 2 files)
        FetchContent_GetProperties(${dep} SOURCE_DIR dir)
        if(NOT dir)
            continue() # not part of this build, or the system's own copy
        endif()
        string(REPLACE "," ";" files "${files}")
        foreach(file IN LISTS files)
            if(NOT EXISTS "${dir}/${file}")
                message(FATAL_ERROR "miyov_third_party_licenses: ${name} has no ${file} in ${dir}")
            endif()
            file(READ "${dir}/${file}" license)
            string(APPEND text "\n\n======== ${name} (${file}) ========\n\n${license}")
        endforeach()
    endforeach()
    file(CONFIGURE OUTPUT "${out}" CONTENT "@text@" @ONLY)
endfunction()
