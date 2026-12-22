// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Private to miyov-text. Never include from other modules or src/framework.
//
// Structure:
//   text.cpp          public C API: validation, context, stats
//   fonts.cpp         FreeType library, faces (memory-mapped files), font
//                     chains, per-character fallback
//   system_fonts.cpp  family and fallback lookup: fontconfig (Linux),
//                     DirectWrite (Windows), well-known paths otherwise
//   atlas.cpp         glyph rasterization and atlas pages
//   shaper.cpp        bidi, itemization, HarfBuzz shaping, line breaking
//   layout_query.cpp  caret, hit testing, selection, caret motion, drawing
//   utf8.hpp          UTF-8 decoding shared by the files above

#pragma once

#include "miyov/text.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>

namespace miyov::text {

// ---- files -----------------------------------------------------------------

// Read-only view of a font file. Files are memory-mapped, so large CJK
// fonts cost shared (page cache) memory, not private memory.
class FontData {
  public:
    FontData() = default;
    FontData(const FontData &) = delete;
    FontData &operator=(const FontData &) = delete;
    ~FontData();

    static std::shared_ptr<FontData> from_memory(const void *data, size_t size);
    static std::shared_ptr<FontData> map_file(const std::string &path_utf8);

    const uint8_t *data() const { return data_; }
    size_t size() const { return size_; }
    // Asks the OS to read a mapped file ahead into memory (without waiting),
    // so later reads (glyph outlines, hinting programs, layout tables) don't
    // wait on the disk. No-op for data held in memory.
    void prefetch() const;

  private:
    std::vector<uint8_t> owned_;
    const uint8_t *data_ = nullptr;
    size_t size_ = 0;
    void *mapping_ = nullptr; // platform mapping handle
};

// ---- faces -----------------------------------------------------------------

// One font file face, shared by every mv_font that uses it.
struct Face {
    Face() = default;
    Face(const Face &) = delete;
    Face &operator=(const Face &) = delete;
    ~Face();

    std::string family;
    std::string key; // path#index or "mem:family"
    std::shared_ptr<FontData> data;
    FT_Face ft = nullptr;
    hb_face_t *hb = nullptr;
    bool bold = false;   // the face itself is bold
    bool italic = false; // the face itself is italic or oblique
    bool color = false;  // has COLR/CPAL or embedded color bitmaps
    float units_per_em = 1000.0f;
    uint64_t serial = 0; // unique per face, for glyph cache keys
    // FreeType size objects per pixel size (26.6), created on demand.
    std::map<int32_t, FT_Size> sizes;

    bool has_codepoint(uint32_t cp) const { return FT_Get_Char_Index(ft, cp) != 0; }
};

// A face used by one mv_font: HarfBuzz font at the font's size plus the
// synthetic style needed to match the requested weight and slant.
struct FontFace {
    Face *face = nullptr;
    hb_font_t *hb = nullptr; // scale = size * 64 (26.6 logical pixels)
    bool synth_bold = false;
    bool synth_italic = false;
    float ascent = 0.0f;
    float descent = 0.0f;
    float line_gap = 0.0f;
};

struct SystemFontMatch {
    std::string path;
    int index = 0;
    std::string family;
    bool bold = false;
    bool italic = false;
};

// Platform font lookup (system_fonts.cpp). Implementations must be callable
// from any thread; they serialize internally.
bool system_find_family(const std::string &family, uint32_t weight, bool italic,
                        SystemFontMatch &out);
// `emoji`: the character is to be shown as an emoji; prefer a color font.
bool system_find_fallback(uint32_t codepoint, uint32_t weight, bool italic,
                          const std::string &preferred_family, bool emoji, SystemFontMatch &out);
// Every text context holds a reference: the platform font database is
// loaded on first lookup and released with the last context, so it costs
// nothing once text is no longer used (and leaves no leak reports).
void system_fonts_retain();
void system_fonts_release();

// ---- glyph atlas -------------------------------------------------------------

struct AtlasPage {
    uint32_t format = MV_PIXEL_A8;
    int32_t size = 0;
    int32_t bpp = 1;
    std::vector<uint8_t> pixels;
    uint64_t id = 0;
    uint64_t version = 1;
    uint64_t dirty_base_version = 0;
    mv_irect dirty{0, 0, 0, 0};
    // shelf packer
    int32_t shelf_y = 0;
    int32_t shelf_h = 0;
    int32_t cursor_x = 0;
};

struct GlyphKey {
    uint64_t face_serial;
    uint32_t glyph;
    int32_t pixel_size_26_6;
    uint8_t subpixel;   // 0..3 (quarter pixels)
    uint8_t synth;      // bit 0 bold, bit 1 italic
    uint8_t aa;         // enum mv_text_antialias
    bool operator==(const GlyphKey &o) const {
        return face_serial == o.face_serial && glyph == o.glyph &&
               pixel_size_26_6 == o.pixel_size_26_6 && subpixel == o.subpixel && synth == o.synth &&
               aa == o.aa;
    }
};

struct GlyphKeyHash {
    size_t operator()(const GlyphKey &k) const {
        uint64_t h = k.face_serial * 0x9E3779B97F4A7C15ULL;
        h ^= (static_cast<uint64_t>(k.glyph) << 20) ^ static_cast<uint64_t>(k.pixel_size_26_6);
        h ^= (static_cast<uint64_t>(k.subpixel) << 56) ^ (static_cast<uint64_t>(k.synth) << 58) ^
             (static_cast<uint64_t>(k.aa) << 60);
        h *= 0xBF58476D1CE4E5B9ULL;
        return static_cast<size_t>(h ^ (h >> 31));
    }
};

struct GlyphEntry {
    int32_t page = -1; // -1: empty glyph (space) or failed
    int32_t x = 0;
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;
    int32_t left = 0; // bitmap left bearing, physical pixels
    int32_t top = 0;  // bitmap top above the baseline, physical pixels
};

class GlyphAtlas {
  public:
    // Rasterize on a miss. Never invalidates entries during a draw call:
    // pages are only dropped by reset().
    const GlyphEntry &get(const FontFace &ff, uint32_t glyph, float pixel_size, uint8_t subpixel,
                          uint32_t aa, FT_Library library);
    AtlasPage &page(int32_t index) { return pages_[static_cast<size_t>(index)]; }
    size_t page_count() const { return pages_.size(); }
    size_t glyph_count() const { return entries_.size(); }
    size_t bytes() const;
    uint64_t rasterized() const { return rasterized_; }
    // True when the atlas grew past its soft limit; the next draw call
    // resets it before emitting anything.
    bool over_budget() const;
    void reset();

  private:
    int32_t allocate(uint32_t format, int32_t w, int32_t h, int32_t &x, int32_t &y);

    std::vector<AtlasPage> pages_;
    std::unordered_map<GlyphKey, GlyphEntry, GlyphKeyHash> entries_;
    uint64_t rasterized_ = 0;
};

uint64_t next_image_id();

// ---- layout ------------------------------------------------------------------

constexpr uint32_t kInvisibleGlyph = 0xFFFFFFFFU;

struct ShapedGlyph {
    uint32_t glyph = 0;   // kInvisibleGlyph for controls (tab) drawn as space
    uint32_t cluster = 0; // absolute byte offset of the cluster start
    float advance = 0.0f; // logical pixels
    float x_offset = 0.0f;
    float y_offset = 0.0f;
    bool unsafe_to_break = false;
};

// A run of glyphs with one font face and one direction, in visual order.
struct GlyphRun {
    size_t start = 0; // bytes, absolute, logical range
    size_t end = 0;
    uint8_t level = 0; // bidi embedding level (odd = RTL)
    int32_t face = 0;  // index into mv_font::faces
    uint32_t script = 0; // hb_script_t
    float x = 0.0f;    // left edge relative to the line's x
    float width = 0.0f;
    std::vector<ShapedGlyph> glyphs;
    bool rtl() const { return (level & 1U) != 0U; }
};

// One caret-addressable unit (a grapheme, or a part of a ligature) on a
// line, in visual order.
struct CaretUnit {
    size_t start = 0;
    size_t end = 0;
    float x0 = 0.0f; // left edge, relative to the layout
    float x1 = 0.0f; // right edge
    bool rtl = false;
};

struct Line {
    size_t start = 0;
    size_t end = 0;          // before "\n" / "\r\n"
    size_t next = 0;         // start of the next line
    bool hard_break = false; // ends with a newline or the text
    bool soft_wrapped = false;
    uint8_t para_level = 0;
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float ascent = 0.0f;
    float descent = 0.0f;
    float baseline = 0.0f;
    float trailing_space = 0.0f; // hanging whitespace advance
    std::vector<GlyphRun> runs; // visual order
    std::vector<CaretUnit> units; // visual order
};

} // namespace miyov::text

struct mv_text_context {
    FT_Library library = nullptr;
    uint32_t antialias = MV_TEXT_AA_GRAYSCALE;
    std::map<std::string, std::shared_ptr<miyov::text::FontData>> memory_fonts; // by folded family
    std::map<std::string, std::string> file_fonts;                            // by folded family
    std::map<std::string, std::string> registered_names; // folded -> as registered
    std::map<std::string, std::unique_ptr<miyov::text::Face>> faces;          // by key
    // System lookups: folded family + style -> face key ("" = not found).
    std::map<std::string, std::string> family_cache;
    miyov::text::GlyphAtlas atlas;
    hb_buffer_t *buffer = nullptr;
    uint64_t next_face_serial = 1;
    uint32_t live_fonts = 0;

    mv_text_context() { miyov::text::system_fonts_retain(); }
    mv_text_context(const mv_text_context &) = delete;
    mv_text_context &operator=(const mv_text_context &) = delete;
    ~mv_text_context();
};

struct mv_font {
    mv_text_context *context = nullptr;
    float size = 0.0f;
    uint32_t weight = MV_FONT_WEIGHT_REGULAR;
    bool italic = false;
    std::string preferred_fallback; // first family of the chain, for fallback hints
    // faces[0..chain_size) come from the family chain; later ones are
    // system fallbacks appended on demand.
    std::vector<miyov::text::FontFace> faces;
    size_t chain_size = 0;
    std::unordered_map<uint32_t, int32_t> fallback_by_codepoint; // -1 = none

    mv_font() = default;
    mv_font(const mv_font &) = delete;
    mv_font &operator=(const mv_font &) = delete;
    ~mv_font();
};

struct mv_text_layout {
    mv_text_context *context = nullptr;
    mv_font *font = nullptr;
    std::string text;
    float max_width = 0.0f;
    uint32_t align = MV_TEXT_ALIGN_START;
    float line_spacing = 1.0f;
    float box_width = 0.0f; // max_width, or the widest line when not wrapping
    mv_text_metrics metrics{};
    std::vector<miyov::text::Line> lines;
    std::vector<uint8_t> grapheme_start; // size text.size() + 1; 1 = boundary
    std::vector<uint8_t> word_break;     // size text.size() + 1; 1 = word boundary
};

namespace miyov::text {

// fonts.cpp
mv_result create_font(mv_text_context &ctx, const mv_font_desc &desc, mv_font *&out);
// Index of the face to use for the grapheme cluster [begin, end) of `text`;
// appends a system fallback face when nothing in the font covers it.
int32_t face_for_cluster(mv_font &font, const std::string &text, size_t begin, size_t end,
                         int32_t preferred);
std::string fold_family(const std::string &family);
bool ensure_size(Face &face, int32_t pixel_size_26_6, FT_Size &out);

// shaper.cpp
mv_result build_layout(mv_text_layout &layout, uint32_t direction);

// utf8 boundaries
void compute_graphemes(const std::string &text, std::vector<uint8_t> &out);
void compute_words(const std::string &text, std::vector<uint8_t> &out);

} // namespace miyov::text
