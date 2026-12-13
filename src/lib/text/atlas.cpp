// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-text: glyph rasterization (FreeType) and the glyph atlas.
//
// Glyphs are rasterized at the physical pixel size with light (vertical
// only) hinting and, below 48 px, at one of four horizontal subpixel
// offsets, so text keeps its shaped advances exactly. Pages are 512 x 512
// shelves of one pixel format (A8, LCD RGBA or premultiplied color);
// a full page starts a new one. Entries are never moved or evicted while a
// draw call runs; when the atlas grows past its soft limit, the next draw
// call starts over with an empty atlas.

#include "text_impl.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

#include FT_BITMAP_H
#include FT_OUTLINE_H
#include FT_SIZES_H

namespace vexel::text {

namespace {

constexpr int32_t kPageSize = 512;
constexpr int32_t kPadding = 1;
constexpr size_t kSoftLimitBytes = 8U * 1024U * 1024U;

int32_t bytes_per_pixel(uint32_t format) { return format == VX_PIXEL_A8 ? 1 : 4; }

} // namespace

uint64_t next_image_id() {
    static std::atomic<uint64_t> counter{0x7E57000000000000ULL};
    return ++counter;
}

size_t GlyphAtlas::bytes() const {
    size_t total = 0;
    for (const auto &p : pages_) {
        total += p.pixels.size();
    }
    return total;
}

bool GlyphAtlas::over_budget() const { return bytes() > kSoftLimitBytes; }

void GlyphAtlas::reset() {
    pages_.clear();
    pages_.shrink_to_fit();
    entries_.clear();
    entries_.rehash(0);
}

int32_t GlyphAtlas::allocate(uint32_t format, int32_t w, int32_t h, int32_t &x, int32_t &y) {
    const int32_t pw = w + kPadding;
    const int32_t ph = h + kPadding;
    if (pw > kPageSize || ph > kPageSize) {
        return -1;
    }
    // Most recent page of this format first: that is where the open shelf is.
    for (size_t n = pages_.size(); n-- > 0;) {
        AtlasPage &p = pages_[n];
        if (p.format != format) {
            continue;
        }
        if (p.cursor_x + pw > kPageSize) { // next shelf
            p.shelf_y += p.shelf_h;
            p.shelf_h = 0;
            p.cursor_x = 0;
        }
        if (p.shelf_y + ph <= kPageSize) {
            x = p.cursor_x;
            y = p.shelf_y;
            p.cursor_x += pw;
            p.shelf_h = std::max(p.shelf_h, ph);
            return static_cast<int32_t>(n);
        }
        break; // the newest page of this format is full
    }
    AtlasPage page;
    page.format = format;
    page.size = kPageSize;
    page.bpp = bytes_per_pixel(format);
    page.pixels.assign(static_cast<size_t>(kPageSize) * kPageSize * page.bpp, 0);
    page.id = next_image_id();
    page.version = 1;
    page.dirty_base_version = 0;
    page.dirty = vx_irect{0, 0, kPageSize, kPageSize};
    page.cursor_x = pw;
    page.shelf_h = ph;
    pages_.push_back(std::move(page));
    x = 0;
    y = 0;
    return static_cast<int32_t>(pages_.size() - 1);
}

namespace {

void mark_dirty(AtlasPage &p, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (p.dirty.width <= 0 || p.dirty.height <= 0) {
        p.dirty = vx_irect{x, y, w, h};
    } else {
        const int32_t x0 = std::min(p.dirty.x, x);
        const int32_t y0 = std::min(p.dirty.y, y);
        const int32_t x1 = std::max(p.dirty.x + p.dirty.width, x + w);
        const int32_t y1 = std::max(p.dirty.y + p.dirty.height, y + h);
        p.dirty = vx_irect{x0, y0, x1 - x0, y1 - y0};
    }
    ++p.version;
}

} // namespace

const GlyphEntry &GlyphAtlas::get(const FontFace &ff, uint32_t glyph, float pixel_size,
                                  uint8_t subpixel, uint32_t aa, FT_Library library) {
    (void)library;
    const int32_t size26 = std::clamp(static_cast<int32_t>(std::lround(pixel_size * 64.0f)), 64,
                                      1024 * 64);
    const uint8_t synth = static_cast<uint8_t>((ff.synth_bold ? 1U : 0U) |
                                               (ff.synth_italic ? 2U : 0U));
    const GlyphKey key{ff.face->serial, glyph, size26, subpixel, synth, static_cast<uint8_t>(aa)};
    auto it = entries_.find(key);
    if (it != entries_.end()) {
        return it->second;
    }
    GlyphEntry entry;
    Face &face = *ff.face;
    FT_Size size = nullptr;
    if (ensure_size(face, size26, size)) {
        FT_Matrix matrix{0x10000L, 0, 0, 0x10000L};
        if (ff.synth_italic) {
            matrix.xy = 0x3333L; // shear 0.2, the slant HarfBuzz applies too
        }
        FT_Vector delta{static_cast<FT_Pos>(subpixel) * 16, 0}; // quarter pixels in 26.6
        FT_Set_Transform(face.ft, &matrix, &delta);
        FT_Int32 flags = FT_LOAD_DEFAULT | FT_LOAD_NO_BITMAP;
        if (face.color) {
            flags = FT_LOAD_COLOR;
        }
        if (aa == VX_TEXT_AA_NONE) {
            flags |= FT_LOAD_TARGET_MONO;
        } else {
            flags |= FT_LOAD_TARGET_LIGHT;
        }
        if (FT_Load_Glyph(face.ft, glyph, flags) == 0) {
            FT_GlyphSlot slot = face.ft->glyph;
            if (ff.synth_bold && slot->format == FT_GLYPH_FORMAT_OUTLINE) {
                const FT_Pos strength = static_cast<FT_Pos>(std::lround(pixel_size * 64.0f * 0.02f));
                FT_Outline_EmboldenXY(&slot->outline, strength, 0);
            }
            FT_Render_Mode mode = FT_RENDER_MODE_NORMAL;
            if (aa == VX_TEXT_AA_NONE) {
                mode = FT_RENDER_MODE_MONO;
            } else if (aa == VX_TEXT_AA_SUBPIXEL) {
                mode = FT_RENDER_MODE_LCD;
            }
            const bool rendered = slot->format == FT_GLYPH_FORMAT_BITMAP ||
                                  FT_Render_Glyph(slot, mode) == 0;
            const FT_Bitmap &bm = slot->bitmap;
            uint32_t format = VX_PIXEL_A8;
            int32_t w = static_cast<int32_t>(bm.width);
            const int32_t h = static_cast<int32_t>(bm.rows);
            if (bm.pixel_mode == FT_PIXEL_MODE_LCD) {
                format = VX_PIXEL_LCD_RGBA;
                w /= 3;
            } else if (bm.pixel_mode == FT_PIXEL_MODE_BGRA) {
                format = VX_PIXEL_RGBA8_PREMUL;
            }
            const bool supported = bm.pixel_mode == FT_PIXEL_MODE_GRAY ||
                                   bm.pixel_mode == FT_PIXEL_MODE_MONO ||
                                   bm.pixel_mode == FT_PIXEL_MODE_LCD ||
                                   bm.pixel_mode == FT_PIXEL_MODE_BGRA;
            if (rendered && supported && w > 0 && h > 0) {
                int32_t x = 0;
                int32_t y = 0;
                const int32_t page_index = allocate(format, w, h, x, y);
                if (page_index >= 0) {
                    AtlasPage &page = pages_[static_cast<size_t>(page_index)];
                    for (int32_t row = 0; row < h; ++row) {
                        const uint8_t *src =
                            bm.buffer + static_cast<ptrdiff_t>(row) * static_cast<ptrdiff_t>(bm.pitch);
                        if (bm.pitch < 0) {
                            src = bm.buffer + static_cast<ptrdiff_t>(h - 1 - row) * -bm.pitch;
                        }
                        uint8_t *dst = page.pixels.data() +
                                       (static_cast<size_t>(y + row) * kPageSize + x) * page.bpp;
                        switch (bm.pixel_mode) {
                        case FT_PIXEL_MODE_GRAY:
                            std::memcpy(dst, src, static_cast<size_t>(w));
                            break;
                        case FT_PIXEL_MODE_MONO:
                            for (int32_t c = 0; c < w; ++c) {
                                dst[c] = (src[c >> 3] & (0x80U >> (c & 7))) != 0 ? 255U : 0U;
                            }
                            break;
                        case FT_PIXEL_MODE_LCD:
                            for (int32_t c = 0; c < w; ++c) {
                                const uint8_t r = src[c * 3];
                                const uint8_t g = src[c * 3 + 1];
                                const uint8_t b = src[c * 3 + 2];
                                dst[c * 4] = r;
                                dst[c * 4 + 1] = g;
                                dst[c * 4 + 2] = b;
                                dst[c * 4 + 3] = std::max(r, std::max(g, b));
                            }
                            break;
                        default: // BGRA premultiplied -> RGBA premultiplied
                            for (int32_t c = 0; c < w; ++c) {
                                dst[c * 4] = src[c * 4 + 2];
                                dst[c * 4 + 1] = src[c * 4 + 1];
                                dst[c * 4 + 2] = src[c * 4];
                                dst[c * 4 + 3] = src[c * 4 + 3];
                            }
                            break;
                        }
                    }
                    mark_dirty(page, x, y, w, h);
                    entry.page = page_index;
                    entry.x = x;
                    entry.y = y;
                    entry.width = w;
                    entry.height = h;
                    entry.left = slot->bitmap_left;
                    entry.top = slot->bitmap_top;
                }
            }
        }
        FT_Set_Transform(face.ft, nullptr, nullptr);
    }
    ++rasterized_;
    return entries_.emplace(key, entry).first->second;
}

} // namespace vexel::text
