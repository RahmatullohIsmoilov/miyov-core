// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// libfontconfig, opened at run time.

#ifndef MIYOV_COMMON_LINUX_FONTCONFIG_DYN_HPP
#define MIYOV_COMMON_LINUX_FONTCONFIG_DYN_HPP

#include <fontconfig/fontconfig.h>

#include "dyn_library.hpp"

#define MV_FONTCONFIG_FUNCTIONS(X) \
    X(FcCharSetAddChar) \
    X(FcCharSetCreate) \
    X(FcCharSetDestroy) \
    X(FcCharSetHasChar) \
    X(FcConfigDestroy) \
    X(FcConfigSubstitute) \
    X(FcDefaultSubstitute) \
    X(FcFontMatch) \
    X(FcFontSetDestroy) \
    X(FcFontSort) \
    X(FcInitLoadConfigAndFonts) \
    X(FcPatternAddBool) \
    X(FcPatternAddCharSet) \
    X(FcPatternAddInteger) \
    X(FcPatternAddString) \
    X(FcPatternCreate) \
    X(FcPatternDestroy) \
    X(FcPatternGetBool) \
    X(FcPatternGetCharSet) \
    X(FcPatternGetInteger) \
    X(FcPatternGetString) \
    X(FcWeightFromOpenType)

namespace miyov::dyn {
MV_DYN_LIBRARY(FontconfigLibrary, "libfontconfig.so.1", MV_FONTCONFIG_FUNCTIONS);
inline FontconfigLibrary fontconfig;
} // namespace miyov::dyn

#define FcCharSetAddChar (::miyov::dyn::fontconfig.FcCharSetAddChar)
#define FcCharSetCreate (::miyov::dyn::fontconfig.FcCharSetCreate)
#define FcCharSetDestroy (::miyov::dyn::fontconfig.FcCharSetDestroy)
#define FcCharSetHasChar (::miyov::dyn::fontconfig.FcCharSetHasChar)
#define FcConfigDestroy (::miyov::dyn::fontconfig.FcConfigDestroy)
#define FcConfigSubstitute (::miyov::dyn::fontconfig.FcConfigSubstitute)
#define FcDefaultSubstitute (::miyov::dyn::fontconfig.FcDefaultSubstitute)
#define FcFontMatch (::miyov::dyn::fontconfig.FcFontMatch)
#define FcFontSetDestroy (::miyov::dyn::fontconfig.FcFontSetDestroy)
#define FcFontSort (::miyov::dyn::fontconfig.FcFontSort)
#define FcInitLoadConfigAndFonts (::miyov::dyn::fontconfig.FcInitLoadConfigAndFonts)
#define FcPatternAddBool (::miyov::dyn::fontconfig.FcPatternAddBool)
#define FcPatternAddCharSet (::miyov::dyn::fontconfig.FcPatternAddCharSet)
#define FcPatternAddInteger (::miyov::dyn::fontconfig.FcPatternAddInteger)
#define FcPatternAddString (::miyov::dyn::fontconfig.FcPatternAddString)
#define FcPatternCreate (::miyov::dyn::fontconfig.FcPatternCreate)
#define FcPatternDestroy (::miyov::dyn::fontconfig.FcPatternDestroy)
#define FcPatternGetBool (::miyov::dyn::fontconfig.FcPatternGetBool)
#define FcPatternGetCharSet (::miyov::dyn::fontconfig.FcPatternGetCharSet)
#define FcPatternGetInteger (::miyov::dyn::fontconfig.FcPatternGetInteger)
#define FcPatternGetString (::miyov::dyn::fontconfig.FcPatternGetString)
#define FcWeightFromOpenType (::miyov::dyn::fontconfig.FcWeightFromOpenType)

#endif // MIYOV_COMMON_LINUX_FONTCONFIG_DYN_HPP
