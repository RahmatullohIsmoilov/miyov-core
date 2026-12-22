// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Private to miyov-text: UTF-8 decoding. Every invalid or truncated
// sequence decodes as U+FFFD covering one byte, the same rule HarfBuzz
// applies, so byte offsets stay consistent across shaping and caret logic.

#pragma once

#include <cstddef>
#include <cstdint>

namespace miyov::text {

constexpr uint32_t kReplacement = 0xFFFDU;

// Decode the code point at `i` (i < n); stores its byte length in *len.
inline uint32_t decode_utf8(const unsigned char *s, size_t n, size_t i, size_t *len) {
    const uint32_t c0 = s[i];
    if (c0 < 0x80U) {
        *len = 1;
        return c0;
    }
    size_t need = 0;
    uint32_t cp = 0;
    uint32_t min = 0;
    if ((c0 & 0xE0U) == 0xC0U) {
        need = 1;
        cp = c0 & 0x1FU;
        min = 0x80U;
    } else if ((c0 & 0xF0U) == 0xE0U) {
        need = 2;
        cp = c0 & 0x0FU;
        min = 0x800U;
    } else if ((c0 & 0xF8U) == 0xF0U) {
        need = 3;
        cp = c0 & 0x07U;
        min = 0x10000U;
    } else {
        *len = 1;
        return kReplacement;
    }
    if (n - i <= need) {
        *len = 1;
        return kReplacement;
    }
    for (size_t k = 1; k <= need; ++k) {
        const uint32_t c = s[i + k];
        if ((c & 0xC0U) != 0x80U) {
            *len = 1;
            return kReplacement;
        }
        cp = (cp << 6U) | (c & 0x3FU);
    }
    if (cp < min || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
        *len = 1;
        return kReplacement;
    }
    *len = need + 1;
    return cp;
}

inline uint32_t decode_utf8(const char *s, size_t n, size_t i, size_t *len) {
    return decode_utf8(reinterpret_cast<const unsigned char *>(s), n, i, len);
}

// Characters that never need a glyph of their own when choosing a font
// (joiners, variation selectors, bidi controls).
inline bool is_default_ignorable(uint32_t cp) {
    return cp == 0x00ADU || cp == 0x034FU || cp == 0x061CU || (cp >= 0x115FU && cp <= 0x1160U) ||
           (cp >= 0x17B4U && cp <= 0x17B5U) || (cp >= 0x180BU && cp <= 0x180FU) ||
           (cp >= 0x200BU && cp <= 0x200FU) || (cp >= 0x202AU && cp <= 0x202EU) ||
           (cp >= 0x2060U && cp <= 0x206FU) || cp == 0x3164U || (cp >= 0xFE00U && cp <= 0xFE0FU) ||
           cp == 0xFEFFU || cp == 0xFFA0U || (cp >= 0xFFF0U && cp <= 0xFFF8U) ||
           (cp >= 0x1BCA0U && cp <= 0x1BCA3U) || (cp >= 0x1D173U && cp <= 0x1D17AU) ||
           (cp >= 0xE0000U && cp <= 0xE0FFFU);
}

// Characters shown as color emoji by default (Unicode Emoji_Presentation,
// approximated by ranges: the pictograph blocks plus the BMP symbols that
// default to emoji style). A text-style character followed by U+FE0F also
// asks for emoji presentation; callers check that separately.
inline bool is_emoji_presentation(uint32_t cp) {
    if (cp >= 0x1F300U && cp <= 0x1FAFFU) {
        return cp < 0x1F3FBU || cp > 0x1F3FFU; // skin-tone modifiers are not standalone emoji
    }
    if (cp >= 0x1F1E6U && cp <= 0x1F1FFU) {
        return true; // regional indicators (flags)
    }
    switch (cp) {
    case 0x1F004U: case 0x1F0CFU: case 0x1F18EU: case 0x231AU: case 0x231BU: case 0x23F0U:
    case 0x23F3U: case 0x25FDU: case 0x25FEU: case 0x2614U: case 0x2615U: case 0x267FU:
    case 0x2693U: case 0x26A1U: case 0x26AAU: case 0x26ABU: case 0x26BDU: case 0x26BEU:
    case 0x26C4U: case 0x26C5U: case 0x26CEU: case 0x26D4U: case 0x26EAU: case 0x26F2U:
    case 0x26F3U: case 0x26F5U: case 0x26FAU: case 0x26FDU: case 0x2705U: case 0x270AU:
    case 0x270BU: case 0x2728U: case 0x274CU: case 0x274EU: case 0x2757U: case 0x27B0U:
    case 0x27BFU: case 0x2B1BU: case 0x2B1CU: case 0x2B50U: case 0x2B55U:
        return true;
    default:
        break;
    }
    return (cp >= 0x1F191U && cp <= 0x1F19AU) || (cp >= 0x23E9U && cp <= 0x23ECU) ||
           (cp >= 0x2648U && cp <= 0x2653U) || (cp >= 0x2753U && cp <= 0x2755U) ||
           (cp >= 0x2795U && cp <= 0x2797U);
}

inline bool is_space(uint32_t cp) {
    return cp == 0x20U || cp == 0x09U || cp == 0xA0U || cp == 0x3000U || cp == 0x1680U ||
           (cp >= 0x2000U && cp <= 0x200AU) || cp == 0x202FU || cp == 0x205FU;
}

} // namespace miyov::text
