# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# Dependencies of miyov-text. All are built from source as static
# libraries at pinned versions (FetchContent), so the same code runs on every
# platform and nothing extra has to be installed. Offline builds: point
# FETCHCONTENT_SOURCE_DIR_<NAME> at a checkout.
#
#   FreeType 2.14.1   (FreeType License, BSD-style)   glyph rasterization
#   HarfBuzz 15.2.0   (MIT)                           OpenType shaping
#   SheenBidi 3.1.0   (Apache-2.0)                    Unicode bidi (UAX #9)
#   libunibreak 8.0.1 (zlib)                          line and grapheme breaks
#                                                     (UAX #14, UAX #29)
#   libpng 1.6.59     (libpng License, BSD-style)     PNG color emoji (CBDT,
#   zlib 1.3.2        (zlib)                          sbix: Noto Color Emoji,
#                                                     Apple Color Emoji)
#
# System font lookup for fallback chains:
#   Linux    fontconfig (apt install libfontconfig-dev); optional, without it
#            only registered fonts and a few well-known paths are used.
#   Windows  DirectWrite system font fallback (dwrite.dll, always present).

include_guard(GLOBAL)
include(FetchContent)

option(MIYOV_WITH_FONTCONFIG "Use fontconfig for system font lookup (Linux)" ON)
option(MIYOV_WITH_PNG_GLYPHS
       "Bitmap color emoji fonts (CBDT/sbix PNG strikes, e.g. Noto Color Emoji) via libpng" ON)

set(MIYOV_FREETYPE_TAG "VER-2-14-1" CACHE STRING "Pinned FreeType tag")
set(MIYOV_HARFBUZZ_TAG "15.2.0" CACHE STRING "Pinned HarfBuzz tag")
set(MIYOV_SHEENBIDI_TAG "v3.1.0" CACHE STRING "Pinned SheenBidi tag")
set(MIYOV_LIBUNIBREAK_TAG "libunibreak_8_0_1" CACHE STRING "Pinned libunibreak tag")
set(MIYOV_LIBPNG_TAG "v1.6.59" CACHE STRING "Pinned libpng tag")
set(MIYOV_ZLIB_TAG "v1.3.2" CACHE STRING "Pinned zlib tag")

# Third-party code is never compiled with the project warning policy.
function(_miyov_quiet_third_party target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W0 /utf-8)
    else()
        target_compile_options(${target} PRIVATE -w)
    endif()
    set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
endfunction()

# Sets MIYOV_TEXT_DEPENDENCIES, the targets miyov-text links.
function(miyov_add_text_dependencies)
    set(MIYOV_HAVE_FONTCONFIG OFF PARENT_SCOPE)
    if(UNIX AND NOT APPLE AND MIYOV_WITH_FONTCONFIG)
        find_package(Fontconfig QUIET)
        if(TARGET Fontconfig::Fontconfig)
            set(MIYOV_HAVE_FONTCONFIG ON PARENT_SCOPE)
        else()
            message(STATUS "MiyovUI: fontconfig not found, system font fallback limited "
                           "(apt install libfontconfig-dev)")
        endif()
    endif()

    if(MIYOV_SYSTEM_DEPS)
        find_package(harfbuzz CONFIG REQUIRED)
        find_package(Freetype REQUIRED)
        find_package(SheenBidi CONFIG REQUIRED)
        find_package(libunibreak CONFIG REQUIRED)
        set(MIYOV_TEXT_DEPENDENCIES harfbuzz::harfbuzz Freetype::Freetype SheenBidi::SheenBidi
            libunibreak::libunibreak PARENT_SCOPE)
        # Color bitmap fonts work when that FreeType was built with libpng.
        set(MIYOV_HAVE_PNG_GLYPHS ${MIYOV_WITH_PNG_GLYPHS} PARENT_SCOPE)
        set(MIYOV_HARFBUZZ_TAG "${harfbuzz_VERSION} (installed)" PARENT_SCOPE)
        set(MIYOV_FREETYPE_TAG "${FREETYPE_VERSION_STRING} (installed)" PARENT_SCOPE)
        return()
    endif()
    set(MIYOV_TEXT_DEPENDENCIES miyov_harfbuzz miyov_freetype miyov_sheenbidi miyov_libunibreak
        PARENT_SCOPE)

    # SOURCE_SUBDIR points at a directory that does not exist, so
    # MakeAvailable only downloads: the targets below are defined here, with
    # exactly the sources and options miyov-text needs.
    FetchContent_Declare(miyov_freetype
        GIT_REPOSITORY https://github.com/freetype/freetype.git
        GIT_TAG ${MIYOV_FREETYPE_TAG}
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR _miyov_none)
    FetchContent_Declare(miyov_harfbuzz
        GIT_REPOSITORY https://github.com/harfbuzz/harfbuzz.git
        GIT_TAG ${MIYOV_HARFBUZZ_TAG}
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR _miyov_none)
    FetchContent_Declare(miyov_sheenbidi
        GIT_REPOSITORY https://github.com/Tehreer/SheenBidi.git
        GIT_TAG ${MIYOV_SHEENBIDI_TAG}
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR _miyov_none)
    FetchContent_Declare(miyov_libunibreak
        GIT_REPOSITORY https://github.com/adah1972/libunibreak.git
        GIT_TAG ${MIYOV_LIBUNIBREAK_TAG}
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR _miyov_none)
    FetchContent_MakeAvailable(miyov_freetype miyov_harfbuzz miyov_sheenbidi miyov_libunibreak)

    # ---- FreeType: TrueType/CFF/OpenType outlines, embedded bitmaps and
    # COLR color glyphs (cmake/freetype/miyov_ftmodule.h). WOFF uses
    # FreeType's bundled zlib; no png, bzip2, brotli or system libraries.
    set(ft "${miyov_freetype_SOURCE_DIR}")
    set(ft_sources
        src/autofit/autofit.c src/base/ftbase.c src/base/ftbbox.c src/base/ftbitmap.c
        src/base/ftdebug.c src/base/ftgasp.c src/base/ftglyph.c src/base/ftinit.c
        src/base/ftmm.c src/base/ftsynth.c src/base/ftsystem.c
        src/cff/cff.c src/psaux/psaux.c src/pshinter/pshinter.c src/psnames/psnames.c
        src/sfnt/sfnt.c src/smooth/smooth.c src/truetype/truetype.c
        src/gzip/ftgzip.c)
    list(TRANSFORM ft_sources PREPEND "${ft}/")
    add_library(miyov_freetype STATIC ${ft_sources})
    target_include_directories(miyov_freetype SYSTEM PUBLIC "$<BUILD_INTERFACE:${ft}/include>")
    target_compile_definitions(miyov_freetype PRIVATE FT2_BUILD_LIBRARY
        "FT_CONFIG_MODULES_H=<miyov_ftmodule.h>")
    target_include_directories(miyov_freetype PRIVATE "${PROJECT_SOURCE_DIR}/cmake/freetype")
    _miyov_quiet_third_party(miyov_freetype)

    # ---- zlib + libpng for PNG glyph strikes (only the read side ends up
    # linked: png.c pulls a few write helpers). Built
    # with hidden symbols and zlib's z_ prefix, so an application or system
    # library with its own zlib/libpng in the process never collides.
    set(MIYOV_HAVE_PNG_GLYPHS OFF PARENT_SCOPE)
    if(MIYOV_WITH_PNG_GLYPHS)
        FetchContent_Declare(miyov_zlib
            GIT_REPOSITORY https://github.com/madler/zlib.git
            GIT_TAG ${MIYOV_ZLIB_TAG}
            GIT_SHALLOW TRUE
            SOURCE_SUBDIR _miyov_none)
        FetchContent_Declare(miyov_libpng
            GIT_REPOSITORY https://github.com/pnggroup/libpng.git
            GIT_TAG ${MIYOV_LIBPNG_TAG}
            GIT_SHALLOW TRUE
            SOURCE_SUBDIR _miyov_none)
        FetchContent_MakeAvailable(miyov_zlib miyov_libpng)

        set(zl "${miyov_zlib_SOURCE_DIR}")
        add_library(miyov_zlib STATIC
            "${zl}/adler32.c" "${zl}/crc32.c" "${zl}/deflate.c" "${zl}/inffast.c"
            "${zl}/inflate.c" "${zl}/inftrees.c" "${zl}/trees.c" "${zl}/zutil.c")
        target_include_directories(miyov_zlib SYSTEM PUBLIC "$<BUILD_INTERFACE:${zl}>")
        target_compile_definitions(miyov_zlib PUBLIC Z_PREFIX)
        set_target_properties(miyov_zlib PROPERTIES C_VISIBILITY_PRESET hidden)
        _miyov_quiet_third_party(miyov_zlib)

        set(lp "${miyov_libpng_SOURCE_DIR}")
        set(lp_config "${CMAKE_CURRENT_BINARY_DIR}/miyov_libpng_config")
        configure_file("${lp}/scripts/pnglibconf.h.prebuilt" "${lp_config}/pnglibconf.h" COPYONLY)
        add_library(miyov_libpng STATIC
            "${lp}/png.c" "${lp}/pngerror.c" "${lp}/pngget.c" "${lp}/pngmem.c" "${lp}/pngread.c"
            "${lp}/pngrio.c" "${lp}/pngrtran.c" "${lp}/pngrutil.c" "${lp}/pngset.c"
            "${lp}/pngtrans.c" "${lp}/pngwio.c" "${lp}/pngwrite.c" "${lp}/pngwtran.c"
            "${lp}/pngwutil.c")
        target_include_directories(miyov_libpng SYSTEM PUBLIC "$<BUILD_INTERFACE:${lp}>" "$<BUILD_INTERFACE:${lp_config}>")
        # Portable C only: no NEON/SSE/VSX/MSA/LSX/RVV files to add per CPU.
        target_compile_definitions(miyov_libpng PRIVATE
            PNG_ARM_NEON_OPT=0 PNG_INTEL_SSE_OPT=0 PNG_POWERPC_VSX_OPT=0 PNG_MIPS_MSA_OPT=0
            PNG_MIPS_MMI_OPT=0 PNG_LOONGARCH_LSX_OPT=0 PNG_RISCV_RVV_OPT=0)
        target_link_libraries(miyov_libpng PUBLIC miyov_zlib)
        set_target_properties(miyov_libpng PROPERTIES C_VISIBILITY_PRESET hidden)
        _miyov_quiet_third_party(miyov_libpng)
        miyov_prefer_size(miyov_zlib)
        miyov_prefer_size(miyov_libpng)

        target_compile_definitions(miyov_freetype PRIVATE FT_CONFIG_OPTION_USE_PNG)
        target_link_libraries(miyov_freetype PRIVATE miyov_libpng)
        set(MIYOV_HAVE_PNG_GLYPHS ON PARENT_SCOPE)
    endif()

    # ---- HarfBuzz: the amalgamated build with its own OpenType font
    # functions (hb-ot); no FreeType, ICU or GLib integration needed.
    set(hb "${miyov_harfbuzz_SOURCE_DIR}")
    add_library(miyov_harfbuzz STATIC "${hb}/src/harfbuzz.cc")
    target_include_directories(miyov_harfbuzz SYSTEM PUBLIC "$<BUILD_INTERFACE:${hb}/src>")
    target_compile_features(miyov_harfbuzz PRIVATE cxx_std_17)
    if(MSVC)
        # The amalgamated harfbuzz.cc exceeds 2^16 COFF sections under /RTCs
        # and ASan instrumentation.
        target_compile_options(miyov_harfbuzz PRIVATE /bigobj)
    else()
        target_compile_options(miyov_harfbuzz PRIVATE -fno-exceptions -fno-rtti)
    endif()
    _miyov_quiet_third_party(miyov_harfbuzz)
    miyov_prefer_size(miyov_harfbuzz) # shaped text is cached

    # ---- SheenBidi (unity build).
    set(sb "${miyov_sheenbidi_SOURCE_DIR}")
    add_library(miyov_sheenbidi STATIC "${sb}/Source/SheenBidi.c")
    target_include_directories(miyov_sheenbidi SYSTEM PUBLIC "$<BUILD_INTERFACE:${sb}/Headers>")
    target_include_directories(miyov_sheenbidi PRIVATE "${sb}/Source")
    target_compile_definitions(miyov_sheenbidi PRIVATE SB_CONFIG_UNITY)
    _miyov_quiet_third_party(miyov_sheenbidi)

    # ---- libunibreak: line, grapheme and word break properties.
    # The sources upstream builds (src/Makefile.am): the *data.c tables are
    # #included by the files that use them, so compiling them on their own
    # defined their symbols twice (MSVC LNK4006 for ub_is_op_east_asian).
    set(ub "${miyov_libunibreak_SOURCE_DIR}/src")
    add_library(miyov_libunibreak STATIC
        "${ub}/unibreakbase.c" "${ub}/unibreakdef.c" "${ub}/linebreak.c" "${ub}/linebreakdata.c"
        "${ub}/linebreakdef.c" "${ub}/eastasianwidthdef.c" "${ub}/emojidef.c"
        "${ub}/graphemebreak.c" "${ub}/wordbreak.c")
    target_include_directories(miyov_libunibreak SYSTEM PUBLIC "$<BUILD_INTERFACE:${ub}>")
    _miyov_quiet_third_party(miyov_libunibreak)
endfunction()
