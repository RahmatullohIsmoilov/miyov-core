# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# Phase 2 dependencies of vexel-text. All are built from source as static
# libraries at pinned versions (FetchContent), so the same code runs on every
# platform and nothing extra has to be installed. Offline builds: point
# FETCHCONTENT_SOURCE_DIR_<NAME> at a checkout.
#
#   FreeType 2.14.1   (FreeType License, BSD-style)   glyph rasterization
#   HarfBuzz 15.2.0   (MIT)                           OpenType shaping
#   SheenBidi 3.1.0   (Apache-2.0)                    Unicode bidi (UAX #9)
#   libunibreak 8.0.1 (zlib)                          line and grapheme breaks
#                                                     (UAX #14, UAX #29)
#
# System font lookup for fallback chains:
#   Linux    fontconfig (apt install libfontconfig-dev); optional, without it
#            only registered fonts and a few well-known paths are used.
#   Windows  DirectWrite system font fallback (dwrite.dll, always present).

include_guard(GLOBAL)
include(FetchContent)

option(VEXEL_WITH_FONTCONFIG "Use fontconfig for system font lookup (Linux)" ON)

set(VEXEL_FREETYPE_TAG "VER-2-14-1" CACHE STRING "Pinned FreeType tag")
set(VEXEL_HARFBUZZ_TAG "15.2.0" CACHE STRING "Pinned HarfBuzz tag")
set(VEXEL_SHEENBIDI_TAG "v3.1.0" CACHE STRING "Pinned SheenBidi tag")
set(VEXEL_LIBUNIBREAK_TAG "libunibreak_8_0_1" CACHE STRING "Pinned libunibreak tag")

# Third-party code is never compiled with the project warning policy.
function(_vexel_quiet_third_party target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W0 /utf-8)
    else()
        target_compile_options(${target} PRIVATE -w)
    endif()
    set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
endfunction()

function(vexel_add_text_dependencies)
    # SOURCE_SUBDIR points at a directory that does not exist, so
    # MakeAvailable only downloads: the targets below are defined here, with
    # exactly the sources and options vexel-text needs.
    FetchContent_Declare(vexel_freetype
        GIT_REPOSITORY https://github.com/freetype/freetype.git
        GIT_TAG ${VEXEL_FREETYPE_TAG}
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR _vexel_none)
    FetchContent_Declare(vexel_harfbuzz
        GIT_REPOSITORY https://github.com/harfbuzz/harfbuzz.git
        GIT_TAG ${VEXEL_HARFBUZZ_TAG}
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR _vexel_none)
    FetchContent_Declare(vexel_sheenbidi
        GIT_REPOSITORY https://github.com/Tehreer/SheenBidi.git
        GIT_TAG ${VEXEL_SHEENBIDI_TAG}
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR _vexel_none)
    FetchContent_Declare(vexel_libunibreak
        GIT_REPOSITORY https://github.com/adah1972/libunibreak.git
        GIT_TAG ${VEXEL_LIBUNIBREAK_TAG}
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR _vexel_none)
    FetchContent_MakeAvailable(vexel_freetype vexel_harfbuzz vexel_sheenbidi vexel_libunibreak)

    # ---- FreeType: TrueType/CFF/OpenType outlines, embedded bitmaps and
    # COLR color glyphs (cmake/freetype/vexel_ftmodule.h). WOFF uses
    # FreeType's bundled zlib; no png, bzip2, brotli or system libraries.
    set(ft "${vexel_freetype_SOURCE_DIR}")
    set(ft_sources
        src/autofit/autofit.c src/base/ftbase.c src/base/ftbbox.c src/base/ftbitmap.c
        src/base/ftdebug.c src/base/ftgasp.c src/base/ftglyph.c src/base/ftinit.c
        src/base/ftmm.c src/base/ftsynth.c src/base/ftsystem.c
        src/cff/cff.c src/psaux/psaux.c src/pshinter/pshinter.c src/psnames/psnames.c
        src/sfnt/sfnt.c src/smooth/smooth.c src/truetype/truetype.c
        src/gzip/ftgzip.c)
    list(TRANSFORM ft_sources PREPEND "${ft}/")
    add_library(vexel_freetype STATIC ${ft_sources})
    target_include_directories(vexel_freetype SYSTEM PUBLIC "${ft}/include")
    target_compile_definitions(vexel_freetype PRIVATE FT2_BUILD_LIBRARY
        "FT_CONFIG_MODULES_H=<vexel_ftmodule.h>")
    target_include_directories(vexel_freetype PRIVATE "${PROJECT_SOURCE_DIR}/cmake/freetype")
    _vexel_quiet_third_party(vexel_freetype)

    # ---- HarfBuzz: the amalgamated build with its own OpenType font
    # functions (hb-ot); no FreeType, ICU or GLib integration needed.
    set(hb "${vexel_harfbuzz_SOURCE_DIR}")
    add_library(vexel_harfbuzz STATIC "${hb}/src/harfbuzz.cc")
    target_include_directories(vexel_harfbuzz SYSTEM PUBLIC "${hb}/src")
    target_compile_features(vexel_harfbuzz PRIVATE cxx_std_17)
    if(MSVC)
        # The amalgamated harfbuzz.cc exceeds 2^16 COFF sections under /RTCs
        # and ASan instrumentation.
        target_compile_options(vexel_harfbuzz PRIVATE /bigobj)
    else()
        target_compile_options(vexel_harfbuzz PRIVATE -fno-exceptions -fno-rtti)
    endif()
    _vexel_quiet_third_party(vexel_harfbuzz)

    # ---- SheenBidi (unity build).
    set(sb "${vexel_sheenbidi_SOURCE_DIR}")
    add_library(vexel_sheenbidi STATIC "${sb}/Source/SheenBidi.c")
    target_include_directories(vexel_sheenbidi SYSTEM PUBLIC "${sb}/Headers")
    target_include_directories(vexel_sheenbidi PRIVATE "${sb}/Source")
    target_compile_definitions(vexel_sheenbidi PRIVATE SB_CONFIG_UNITY)
    _vexel_quiet_third_party(vexel_sheenbidi)

    # ---- libunibreak: line, grapheme and word break properties.
    set(ub "${vexel_libunibreak_SOURCE_DIR}/src")
    add_library(vexel_libunibreak STATIC
        "${ub}/unibreakbase.c" "${ub}/unibreakdef.c" "${ub}/linebreak.c" "${ub}/linebreakdata.c"
        "${ub}/linebreakdef.c" "${ub}/linebreakauxdata.c" "${ub}/graphemebreak.c"
        "${ub}/graphemebreakdata.c" "${ub}/indicconjunctbreakdata.c" "${ub}/wordbreak.c"
        "${ub}/wordbreakdata.c" "${ub}/emojidef.c" "${ub}/emojidata.c"
        "${ub}/eastasianwidthdef.c" "${ub}/eastasianwidthdata.c")
    target_include_directories(vexel_libunibreak SYSTEM PUBLIC "${ub}")
    _vexel_quiet_third_party(vexel_libunibreak)

    set(VEXEL_HAVE_FONTCONFIG OFF PARENT_SCOPE)
    if(UNIX AND NOT APPLE AND VEXEL_WITH_FONTCONFIG)
        find_package(Fontconfig QUIET)
        if(TARGET Fontconfig::Fontconfig)
            set(VEXEL_HAVE_FONTCONFIG ON PARENT_SCOPE)
        else()
            message(STATUS "VexelUI: fontconfig not found, system font fallback limited "
                           "(apt install libfontconfig-dev)")
        endif()
    endif()
endfunction()
