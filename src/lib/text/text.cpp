// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-text: public C API. Validates arguments, converts C++ exceptions
// (allocation failures) into mv_result codes and forwards to fonts.cpp,
// shaper.cpp and layout_query.cpp.

#include "text_impl.hpp"
#include <miyov_abi.hpp>

#include FT_LCD_FILTER_H
#include FT_SIZES_H

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <new>

namespace miyov::text {
mv_result layout_hit_test(const mv_text_layout &L, mv_point p, size_t &out);
mv_result layout_caret_rect(const mv_text_layout &L, size_t off, mv_rect &out);
mv_result layout_selection_rects(const mv_text_layout &L, size_t a, size_t b, mv_rect *rects,
                                 size_t capacity, size_t &count);
mv_result layout_move_caret(const mv_text_layout &L, size_t off, uint32_t motion, size_t &out);
mv_result layout_draw(const mv_text_layout &L, mv_point origin, float scale, const mv_rect *clip,
                      mv_glyph_batch_fn callback, void *userdata);
} // namespace miyov::text

mv_text_context::~mv_text_context() {
    atlas.reset();
    faces.clear(); // FT faces before the library
    if (buffer != nullptr) {
        hb_buffer_destroy(buffer);
    }
    if (library != nullptr) {
        FT_Done_FreeType(library);
    }
    miyov::text::system_fonts_release();
}

namespace {

// Text, glyph and font sizes are capped so that every intermediate value
// fits comfortably in HarfBuzz's 26.6 and int32 arithmetic.
constexpr size_t kMaxTextBytes = 64U * 1024U * 1024U;
constexpr float kMaxFontSize = 4096.0f;
constexpr float kMaxScale = 16.0f;

template <typename F> mv_result guarded(F &&f) {
    try {
        return f();
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return MV_ERROR_UNKNOWN;
    }
}

bool finite_point(mv_point p) { return std::isfinite(p.x) && std::isfinite(p.y); }

} // namespace

extern "C" {

mv_result mv_text_context_create(mv_text_context **out_context) {
    if (out_context == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    *out_context = nullptr;
    return guarded([&]() -> mv_result {
        auto ctx = std::make_unique<mv_text_context>();
        if (FT_Init_FreeType(&ctx->library) != 0) {
            ctx->library = nullptr;
            return MV_ERROR_PLATFORM;
        }
        FT_Library_SetLcdFilter(ctx->library, FT_LCD_FILTER_DEFAULT);
        ctx->buffer = hb_buffer_create();
        if (hb_buffer_allocation_successful(ctx->buffer) == 0) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        *out_context = ctx.release(); // ownership passes to the caller
        return MV_OK;
    });
}

void mv_text_context_destroy(mv_text_context *context) {
    std::unique_ptr<mv_text_context> owner(context);
}

mv_result mv_text_context_set_antialias(mv_text_context *context, uint32_t mode) {
    if (context == nullptr || mode > MV_TEXT_AA_NONE) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (context->antialias != mode) {
        context->antialias = mode;
        context->atlas.reset();
    }
    return MV_OK;
}

mv_result mv_text_context_trim(mv_text_context *context) {
    if (context == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    context->atlas.reset();
    for (auto &entry : context->faces) {
        auto &sizes = entry.second->sizes;
        for (auto &s : sizes) {
            FT_Done_Size(s.second);
        }
        sizes.clear();
    }
    return MV_OK;
}

mv_result mv_text_context_get_stats(const mv_text_context *context, mv_text_stats *out_stats) {
    if (context == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    mv_text_stats st{};
    st.face_count = static_cast<uint32_t>(context->faces.size());
    st.atlas_pages = static_cast<uint32_t>(context->atlas.page_count());
    st.glyphs_cached = static_cast<uint32_t>(context->atlas.glyph_count());
    st.atlas_bytes = context->atlas.bytes();
    st.glyphs_rasterized = context->atlas.rasterized();
    return miyov::abi::write(out_stats, st) ? MV_OK : MV_ERROR_INVALID_ARGUMENT;
}

mv_result mv_font_register_memory(mv_text_context *context, const char *family, const void *data,
                                  size_t size) {
    if (context == nullptr || family == nullptr || family[0] == '\0' || data == nullptr ||
        size == 0) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return guarded([&]() -> mv_result {
        const std::string folded = miyov::text::fold_family(family);
        if (context->memory_fonts.count(folded) != 0 || context->file_fonts.count(folded) != 0) {
            return MV_ERROR_ALREADY_EXISTS;
        }
        context->memory_fonts.emplace(folded, miyov::text::FontData::from_memory(data, size));
        context->registered_names[folded] = family;
        context->family_cache.clear();
        return MV_OK;
    });
}

mv_result mv_font_register_file(mv_text_context *context, const char *family,
                                const char *path_utf8) {
    if (context == nullptr || family == nullptr || family[0] == '\0' || path_utf8 == nullptr ||
        path_utf8[0] == '\0') {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return guarded([&]() -> mv_result {
        const std::string folded = miyov::text::fold_family(family);
        if (context->memory_fonts.count(folded) != 0 || context->file_fonts.count(folded) != 0) {
            return MV_ERROR_ALREADY_EXISTS;
        }
        context->file_fonts.emplace(folded, path_utf8);
        context->registered_names[folded] = family;
        context->family_cache.clear();
        return MV_OK;
    });
}

mv_result mv_font_create(mv_text_context *context, const mv_font_desc *desc, mv_font **out_font) {
    if (out_font != nullptr) {
        *out_font = nullptr;
    }
    mv_font_desc given;
    if (!miyov::abi::read(desc, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    desc = &given;
    if (context == nullptr ||
        out_font == nullptr || !std::isfinite(desc->size) || desc->size <= 0.0f ||
        desc->size > kMaxFontSize) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return guarded([&]() -> mv_result {
        mv_font *font = nullptr;
        const mv_result r = miyov::text::create_font(*context, *desc, font);
        if (r == MV_OK) {
            *out_font = font;
        }
        return r;
    });
}

void mv_font_destroy(mv_font *font) { std::unique_ptr<mv_font> owner(font); }

mv_result mv_font_get_metrics(const mv_font *font, mv_font_metrics *out_metrics) {
    if (font == nullptr || out_metrics == nullptr || font->faces.empty()) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    const auto &ff = font->faces.front();
    out_metrics->ascent = ff.ascent;
    out_metrics->descent = ff.descent;
    out_metrics->line_gap = ff.line_gap;
    out_metrics->line_height = ff.ascent + ff.descent + ff.line_gap;
    return MV_OK;
}

size_t mv_font_get_face_family(const mv_font *font, size_t index, char *buffer,
                               size_t buffer_size) {
    if (font == nullptr || index >= font->faces.size()) {
        if (buffer != nullptr && buffer_size > 0) {
            buffer[0] = '\0';
        }
        return 0;
    }
    const std::string &name = font->faces[index].face->family;
    if (buffer != nullptr && buffer_size > 0) {
        const size_t n = std::min(name.size(), buffer_size - 1);
        std::memcpy(buffer, name.data(), n);
        buffer[n] = '\0';
    }
    return name.size();
}

mv_result mv_font_prefetch(mv_font *font) {
    if (font == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    const size_t n = std::min(font->chain_size, font->faces.size());
    for (size_t i = 0; i < n; ++i) {
        const miyov::text::Face *face = font->faces[i].face;
        if (face != nullptr && face->data) {
            face->data->prefetch();
        }
    }
    return MV_OK;
}

mv_result mv_text_layout_create(mv_text_context *context, const mv_text_layout_desc *desc,
                                mv_text_layout **out_layout) {
    if (out_layout != nullptr) {
        *out_layout = nullptr;
    }
    mv_text_layout_desc given;
    if (!miyov::abi::read(desc, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    desc = &given;
    if (context == nullptr ||
        out_layout == nullptr || (desc->utf8 == nullptr && desc->utf8_length != 0) ||
        desc->font == nullptr || desc->font->context != context ||
        desc->utf8_length > kMaxTextBytes || desc->direction > MV_TEXT_DIRECTION_RTL ||
        desc->align > MV_TEXT_ALIGN_RIGHT || !std::isfinite(desc->max_width) ||
        !std::isfinite(desc->line_spacing) || desc->line_spacing < 0.0f ||
        desc->line_spacing > 100.0f) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return guarded([&]() -> mv_result {
        auto layout = std::make_unique<mv_text_layout>();
        layout->context = context;
        layout->font = desc->font;
        if (desc->utf8_length > 0) {
            layout->text.assign(desc->utf8, desc->utf8_length);
        }
        layout->max_width = std::max(0.0f, desc->max_width);
        layout->align = desc->align;
        layout->line_spacing = desc->line_spacing > 0.0f ? desc->line_spacing : 1.0f;
        const mv_result r = miyov::text::build_layout(*layout, desc->direction);
        if (r != MV_OK) {
            return r;
        }
        *out_layout = layout.release(); // ownership passes to the caller
        return MV_OK;
    });
}

void mv_text_layout_destroy(mv_text_layout *layout) {
    std::unique_ptr<mv_text_layout> owner(layout);
}

mv_result mv_text_layout_get_metrics(const mv_text_layout *layout, mv_text_metrics *out_metrics) {
    if (layout == nullptr || out_metrics == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    *out_metrics = layout->metrics;
    return MV_OK;
}

mv_result mv_text_layout_get_line(const mv_text_layout *layout, uint32_t index,
                                  mv_text_line *out_line) {
    if (layout == nullptr || out_line == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (index >= layout->lines.size()) {
        return MV_ERROR_NOT_FOUND;
    }
    const auto &l = layout->lines[index];
    out_line->byte_start = l.start;
    out_line->byte_end = l.end;
    out_line->x = l.x;
    out_line->y = l.y;
    out_line->width = l.width;
    out_line->height = l.height;
    out_line->baseline = l.baseline;
    out_line->direction =
        (l.para_level & 1U) != 0U ? MV_TEXT_DIRECTION_RTL : MV_TEXT_DIRECTION_LTR;
    return MV_OK;
}

mv_result mv_text_layout_hit_test(const mv_text_layout *layout, mv_point point,
                                  size_t *out_byte_offset) {
    if (layout == nullptr || out_byte_offset == nullptr || !finite_point(point)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::text::layout_hit_test(*layout, point, *out_byte_offset);
}

mv_result mv_text_layout_get_line_clusters(const mv_text_layout *layout, uint32_t line_index,
                                          mv_text_cluster *clusters, size_t capacity, size_t *out_count) {
    if (layout == nullptr || out_count == nullptr || (clusters == nullptr && capacity != 0)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    *out_count = 0;
    if (line_index >= layout->lines.size()) {
        return MV_ERROR_NOT_FOUND;
    }
    const auto &units = layout->lines[line_index].units; // visual order
    const size_t n = units.size();
    *out_count = n;
    if (clusters == nullptr || capacity == 0) {
        return n == 0 ? MV_OK : MV_ERROR_LIMIT_REACHED;
    }
    // Logical order: sort the unit indexes by their first byte. Units of a
    // left-to-right line are already in order, so check before sorting.
    std::vector<uint32_t> order;
    try {
        order.resize(n);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    bool sorted = true;
    for (size_t i = 0; i < n; ++i) {
        order[i] = static_cast<uint32_t>(i);
        if (i > 0 && units[i].start < units[i - 1].start) {
            sorted = false;
        }
    }
    if (!sorted) {
        std::sort(order.begin(), order.end(),
                  [&units](uint32_t a, uint32_t b) { return units[a].start < units[b].start; });
    }
    const size_t m = std::min(n, capacity);
    for (size_t i = 0; i < m; ++i) {
        const auto &u = units[order[i]];
        clusters[i].byte_start = u.start;
        clusters[i].byte_end = u.end;
        clusters[i].x = std::min(u.x0, u.x1);
        clusters[i].width = std::fabs(u.x1 - u.x0);
        clusters[i].direction = u.rtl ? MV_TEXT_DIRECTION_RTL : MV_TEXT_DIRECTION_LTR;
    }
    return m < n ? MV_ERROR_LIMIT_REACHED : MV_OK;
}

mv_result mv_text_layout_caret_rect(const mv_text_layout *layout, size_t byte_offset,
                                    mv_rect *out_rect) {
    if (layout == nullptr || out_rect == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::text::layout_caret_rect(*layout, byte_offset, *out_rect);
}

mv_result mv_text_layout_selection_rects(const mv_text_layout *layout, size_t start, size_t end,
                                         mv_rect *rects, size_t capacity, size_t *out_count) {
    if (layout == nullptr || out_count == nullptr || (rects == nullptr && capacity != 0)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::text::layout_selection_rects(*layout, start, end, rects, capacity, *out_count);
}

mv_result mv_text_layout_move_caret(const mv_text_layout *layout, size_t byte_offset,
                                    uint32_t motion, size_t *out_byte_offset) {
    if (layout == nullptr || out_byte_offset == nullptr || motion > MV_CARET_VISUAL_RIGHT) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return guarded([&]() {
        return miyov::text::layout_move_caret(*layout, byte_offset, motion, *out_byte_offset);
    });
}

mv_result mv_text_layout_draw(const mv_text_layout *layout, mv_point origin, float scale,
                              const mv_rect *clip, mv_glyph_batch_fn callback, void *userdata) {
    if (layout == nullptr || callback == nullptr || !finite_point(origin) ||
        !std::isfinite(scale) || scale <= 0.0f || scale > kMaxScale ||
        (clip != nullptr && (!std::isfinite(clip->x) || !std::isfinite(clip->y) ||
                             !std::isfinite(clip->width) || !std::isfinite(clip->height)))) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (std::fabs(origin.x) > 1.0e7f || std::fabs(origin.y) > 1.0e7f) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return guarded(
        [&]() { return miyov::text::layout_draw(*layout, origin, scale, clip, callback, userdata); });
}

namespace {

// One well-formed UTF-8 code point at `at` (no overlongs, surrogates or
// values past U+10FFFF), its value and length; false otherwise.
bool decode_utf8(const char *s, size_t len, size_t at, char32_t &cp, size_t &n) {
    const auto b0 = static_cast<unsigned char>(s[at]);
    if (b0 < 0x80U) {
        cp = b0;
        n = 1;
        return true;
    }
    uint32_t min = 0;
    if (b0 >= 0xC2U && b0 <= 0xDFU) {
        n = 2, cp = b0 & 0x1FU, min = 0x80U;
    } else if (b0 >= 0xE0U && b0 <= 0xEFU) {
        n = 3, cp = b0 & 0x0FU, min = 0x800U;
    } else if (b0 >= 0xF0U && b0 <= 0xF4U) {
        n = 4, cp = b0 & 0x07U, min = 0x10000U;
    } else {
        return false;
    }
    if (len - at < n) {
        return false;
    }
    for (size_t i = 1; i < n; ++i) {
        const auto b = static_cast<unsigned char>(s[at + i]);
        if ((b & 0xC0U) != 0x80U) {
            return false;
        }
        cp = (cp << 6) | (b & 0x3FU);
    }
    return cp >= min && cp <= 0x10FFFFU && !(cp >= 0xD800U && cp <= 0xDFFFU);
}

// Code points whose grapheme break property (UAX #29) is Other or Control,
// in the scripts UI text is mostly made of: Latin, Greek, Cyrillic, common
// punctuation, kana and CJK ideographs. Between two of these there is
// always a cluster boundary (GB999, or GB4/GB5 for controls), except CR LF,
// so CR is left out. The combining marks inside these blocks are left out
// too: U+00AD, U+0483..U+0489, U+302A..U+302F, U+3099..U+309A.
bool always_breaks(char32_t cp) {
    if (cp < 0x80U) {
        return cp != U'\r';
    }
    return (cp >= 0x00A0U && cp <= 0x00ACU) || (cp >= 0x00AEU && cp <= 0x02FFU) ||
           (cp >= 0x0370U && cp <= 0x0482U) || (cp >= 0x048AU && cp <= 0x052FU) ||
           (cp >= 0x1E00U && cp <= 0x1FFFU) || (cp >= 0x2010U && cp <= 0x2027U) ||
           (cp >= 0x2030U && cp <= 0x205EU) || (cp >= 0x20A0U && cp <= 0x20C0U) ||
           (cp >= 0x3000U && cp <= 0x3029U) || (cp >= 0x3041U && cp <= 0x3096U) ||
           (cp >= 0x30A0U && cp <= 0x30FFU) || (cp >= 0x3400U && cp <= 0x4DBFU) ||
           (cp >= 0x4E00U && cp <= 0x9FFFU) || (cp >= 0xFF01U && cp <= 0xFF60U);
}

} // namespace

size_t mv_utf8_next_grapheme(const char *utf8, size_t length, size_t byte_offset) {
    if (utf8 == nullptr || byte_offset >= length) {
        return length;
    }
    // Most text needs no segmentation run: a code point from the common
    // scripts followed by another (or by the end) is a cluster of its own.
    // This keeps per-character callers (TextArea's accessibility runs) from
    // allocating and running the segmenter for every character.
    char32_t cp = 0;
    size_t n = 0;
    if (decode_utf8(utf8, length, byte_offset, cp, n) && always_breaks(cp)) {
        const size_t next = byte_offset + n;
        char32_t cp2 = 0;
        size_t n2 = 0;
        if (next == length || (decode_utf8(utf8, length, next, cp2, n2) && always_breaks(cp2))) {
            return next;
        }
    }
    try {
        std::vector<uint8_t> flags;
        // Graphemes never span more than a few dozen bytes in practice; look
        // at a window around the offset instead of the whole string.
        const size_t from = byte_offset > 256 ? byte_offset - 256 : 0;
        const size_t to = std::min(length, byte_offset + 256);
        miyov::text::compute_graphemes(std::string(utf8 + from, to - from), flags);
        for (size_t i = byte_offset - from + 1; i < flags.size(); ++i) {
            if (flags[i] != 0U) {
                return std::min(from + i, length);
            }
        }
    } catch (...) {
    }
    return length;
}

size_t mv_utf8_prev_grapheme(const char *utf8, size_t length, size_t byte_offset) {
    if (utf8 == nullptr || byte_offset == 0) {
        return 0;
    }
    byte_offset = std::min(byte_offset, length);
    try {
        std::vector<uint8_t> flags;
        const size_t from = byte_offset > 256 ? byte_offset - 256 : 0;
        const size_t to = std::min(length, byte_offset + 256);
        miyov::text::compute_graphemes(std::string(utf8 + from, to - from), flags);
        for (size_t i = byte_offset - from; i-- > 0;) {
            if (flags[i] != 0U) {
                return from + i;
            }
        }
    } catch (...) {
    }
    return 0;
}

} // extern "C"
