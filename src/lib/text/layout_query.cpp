// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-text: queries on a built layout (carets, hit testing, selections,
// caret motion) and glyph drawing. Everything works on the caret units
// recorded per line (shaper.cpp): graphemes, or equal parts of a ligature,
// in visual order with their screen x range and direction.

#include "text_impl.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>

namespace miyov::text {

namespace {

size_t snap_back(const mv_text_layout &L, size_t off) {
    off = std::min(off, L.text.size());
    while (off > 0 && L.grapheme_start[off] == 0U) {
        --off;
    }
    return off;
}

size_t next_boundary(const std::vector<uint8_t> &flags, size_t off, size_t n) {
    if (off >= n) {
        return n;
    }
    ++off;
    while (off < n && flags[off] == 0U) {
        ++off;
    }
    return off;
}

size_t prev_boundary(const std::vector<uint8_t> &flags, size_t off) {
    if (off == 0) {
        return 0;
    }
    --off;
    while (off > 0 && flags[off] == 0U) {
        --off;
    }
    return off;
}

// Line that shows a caret at `off`: an offset where a line wraps belongs
// to the next line; offsets inside a line separator belong to its line.
size_t line_for_offset(const mv_text_layout &L, size_t off) {
    const size_t count = L.lines.size();
    for (size_t i = 0; i < count; ++i) {
        const Line &l = L.lines[i];
        const bool last = i + 1 == count;
        if (off < l.start) {
            continue;
        }
        if (off < l.end || last) {
            return i;
        }
        if (l.hard_break && off < l.next) {
            return i;
        }
        if (l.hard_break && off == l.end) {
            return i;
        }
    }
    return count == 0 ? 0 : count - 1;
}

float caret_x(const mv_text_layout &L, const Line &l, size_t off) {
    if (l.units.empty()) {
        return l.x;
    }
    for (const auto &u : l.units) {
        if (u.start == off) {
            return u.rtl ? u.x1 : u.x0;
        }
    }
    // End of the line: trailing edge of the logically last unit.
    const CaretUnit *last = &l.units.front();
    for (const auto &u : l.units) {
        if (u.end > last->end) {
            last = &u;
        }
    }
    if (off >= last->end || off >= l.end) {
        return last->rtl ? last->x0 : last->x1;
    }
    // Inside a unit (should not happen after snapping): its leading edge.
    for (const auto &u : l.units) {
        if (off > u.start && off < u.end) {
            return u.rtl ? u.x1 : u.x0;
        }
    }
    (void)L;
    return l.x;
}

bool segment_is_space(const std::string &t, size_t a, size_t b) {
    for (size_t i = a; i < b;) {
        size_t len = 1;
        const uint32_t cp = decode_utf8(t.data(), t.size(), i, &len);
        if (!is_space(cp) && cp != '\n' && cp != '\r') {
            const bool punct = cp < 0x80U && std::ispunct(static_cast<int>(cp)) != 0;
            if (!punct) {
                return false;
            }
        }
        i += len;
    }
    return true;
}

} // namespace

mv_result layout_hit_test(const mv_text_layout &L, mv_point p, size_t &out) {
    if (L.lines.empty()) {
        out = 0;
        return MV_OK;
    }
    size_t li = L.lines.size() - 1;
    for (size_t i = 0; i < L.lines.size(); ++i) {
        if (p.y < L.lines[i].y + L.lines[i].height) {
            li = i;
            break;
        }
    }
    const Line &l = L.lines[li];
    if (l.units.empty()) {
        out = l.start;
        return MV_OK;
    }
    const CaretUnit *hit = nullptr;
    bool left_half = true;
    if (p.x < l.units.front().x0) {
        hit = &l.units.front();
        left_half = true;
    } else if (p.x >= l.units.back().x1) {
        hit = &l.units.back();
        left_half = false;
    } else {
        for (const auto &u : l.units) {
            if (p.x >= u.x0 && p.x < u.x1) {
                hit = &u;
                left_half = p.x < (u.x0 + u.x1) * 0.5f;
                break;
            }
        }
        if (hit == nullptr) { // in a gap between units: nearest
            float best = std::numeric_limits<float>::max();
            for (const auto &u : l.units) {
                const float d = std::min(std::fabs(p.x - u.x0), std::fabs(p.x - u.x1));
                if (d < best) {
                    best = d;
                    hit = &u;
                    left_half = std::fabs(p.x - u.x0) <= std::fabs(p.x - u.x1);
                }
            }
        }
    }
    size_t off = left_half ? (hit->rtl ? hit->end : hit->start) : (hit->rtl ? hit->start : hit->end);
    if (off > l.end) {
        off = l.end;
    }
    if (l.soft_wrapped && off >= l.end && li + 1 < L.lines.size()) {
        off = snap_back(L, prev_boundary(L.grapheme_start, l.end));
        off = std::max(off, l.start);
    }
    out = off;
    return MV_OK;
}

mv_result layout_caret_rect(const mv_text_layout &L, size_t off, mv_rect &out) {
    off = snap_back(L, off);
    if (L.lines.empty()) {
        out = mv_rect{0.0f, 0.0f, 0.0f, 0.0f};
        return MV_OK;
    }
    const Line &l = L.lines[line_for_offset(L, off)];
    const size_t clamped = std::min(off, l.end);
    out = mv_rect{caret_x(L, l, clamped), l.y, 0.0f, l.height};
    return MV_OK;
}

mv_result layout_selection_rects(const mv_text_layout &L, size_t a, size_t b, mv_rect *rects,
                                 size_t capacity, size_t &count) {
    const size_t s = snap_back(L, std::min(a, b));
    size_t e = std::min(std::max(a, b), L.text.size());
    while (e < L.text.size() && L.grapheme_start[e] == 0U) {
        ++e;
    }
    count = 0;
    auto push = [&](float x0, float x1, const Line &l) {
        if (x1 <= x0) {
            return;
        }
        if (count < capacity && rects != nullptr) {
            rects[count] = mv_rect{x0, l.y, x1 - x0, l.height};
        }
        ++count;
    };
    if (s >= e) {
        return MV_OK;
    }
    const float newline_width = L.font->size * 0.3f;
    for (const Line &l : L.lines) {
        if (l.next <= s) {
            continue;
        }
        if (l.start >= e) {
            break;
        }
        bool open = false;
        float x0 = 0.0f;
        float x1 = 0.0f;
        float left_edge = l.x;
        float right_edge = l.x;
        bool any = false;
        for (const auto &u : l.units) {
            if (!any) {
                left_edge = u.x0;
                any = true;
            }
            right_edge = u.x1;
            const bool selected = u.start < e && s < u.end;
            if (selected) {
                if (open && std::fabs(u.x0 - x1) < 0.01f) {
                    x1 = u.x1;
                } else {
                    if (open) {
                        push(x0, x1, l);
                    }
                    x0 = u.x0;
                    x1 = u.x1;
                    open = true;
                }
            } else if (open) {
                push(x0, x1, l);
                open = false;
            }
        }
        if (open) {
            push(x0, x1, l);
        }
        // A selected line separator shows as a small box at the paragraph end.
        if (l.hard_break && l.next > l.end && s <= l.end && e > l.end) {
            if ((l.para_level & 1U) != 0U) {
                const float edge = any ? left_edge : l.x;
                push(edge - newline_width, edge, l);
            } else {
                const float edge = any ? right_edge : l.x;
                push(edge, edge + newline_width, l);
            }
        }
    }
    return count > capacity ? MV_ERROR_LIMIT_REACHED : MV_OK;
}

mv_result layout_move_caret(const mv_text_layout &L, size_t off, uint32_t motion, size_t &out) {
    const size_t n = L.text.size();
    off = snap_back(L, off);
    out = off;
    switch (motion) {
    case MV_CARET_PREV_CHAR:
        out = prev_boundary(L.grapheme_start, off);
        return MV_OK;
    case MV_CARET_NEXT_CHAR:
        out = next_boundary(L.grapheme_start, off, n);
        return MV_OK;
    case MV_CARET_NEXT_WORD: {
        size_t o = off;
        size_t b = next_boundary(L.word_break, o, n);
        while (b < n && segment_is_space(L.text, o, b)) {
            o = b;
            b = next_boundary(L.word_break, o, n);
        }
        out = snap_back(L, b);
        return MV_OK;
    }
    case MV_CARET_PREV_WORD: {
        size_t o = off;
        size_t b = prev_boundary(L.word_break, o);
        while (b > 0 && segment_is_space(L.text, b, o)) {
            o = b;
            b = prev_boundary(L.word_break, o);
        }
        out = snap_back(L, b);
        return MV_OK;
    }
    default:
        break;
    }
    if (L.lines.empty()) {
        return MV_OK;
    }
    const size_t li = line_for_offset(L, off);
    const Line &l = L.lines[li];
    auto line_end = [&](const Line &line, size_t index) {
        if (line.soft_wrapped && index + 1 < L.lines.size() && line.end > line.start) {
            return std::max(line.start, snap_back(L, prev_boundary(L.grapheme_start, line.end)));
        }
        return line.end;
    };
    switch (motion) {
    case MV_CARET_LINE_START:
        out = l.start;
        return MV_OK;
    case MV_CARET_LINE_END:
        out = line_end(l, li);
        return MV_OK;
    case MV_CARET_LINE_UP:
    case MV_CARET_LINE_DOWN: {
        const bool up = motion == MV_CARET_LINE_UP;
        if (up && li == 0) {
            out = 0;
            return MV_OK;
        }
        if (!up && li + 1 >= L.lines.size()) {
            out = n;
            return MV_OK;
        }
        const Line &target = L.lines[up ? li - 1 : li + 1];
        const float x = caret_x(L, l, std::min(off, l.end));
        return layout_hit_test(L, mv_point{x, target.y + target.height * 0.5f}, out);
    }
    case MV_CARET_VISUAL_LEFT:
    case MV_CARET_VISUAL_RIGHT: {
        const bool right = motion == MV_CARET_VISUAL_RIGHT;
        const float cx = caret_x(L, l, std::min(off, l.end));
        const size_t last_offset = line_end(l, li);
        bool found = false;
        float best = std::numeric_limits<float>::max();
        for (size_t o = l.start; o <= last_offset; o = next_boundary(L.grapheme_start, o, n)) {
            if (o != off) {
                const float x = caret_x(L, l, o);
                const float d = right ? x - cx : cx - x;
                if (d > 0.01f && d < best) {
                    best = d;
                    out = o;
                    found = true;
                }
            }
            if (o >= last_offset) {
                break;
            }
        }
        if (found) {
            return MV_OK;
        }
        // Off the end of the line: continue on the neighbouring line.
        const bool rtl = (l.para_level & 1U) != 0U;
        const bool forward = right != rtl; // logical direction
        if (forward && li + 1 < L.lines.size()) {
            out = L.lines[li + 1].start;
        } else if (!forward && li > 0) {
            out = line_end(L.lines[li - 1], li - 1);
        }
        return MV_OK;
    }
    default:
        return MV_ERROR_INVALID_ARGUMENT;
    }
}

mv_result layout_draw(const mv_text_layout &L, mv_point origin, float scale, const mv_rect *clip,
                      mv_glyph_batch_fn callback, void *userdata) {
    mv_text_context &ctx = *L.context;
    GlyphAtlas &atlas = ctx.atlas;
    if (atlas.over_budget()) {
        atlas.reset();
    }
    std::vector<mv_image_quad> quads;
    int32_t current_page = -1;
    auto flush = [&]() {
        if (current_page < 0 || quads.empty()) {
            quads.clear();
            return;
        }
        AtlasPage &page = atlas.page(current_page);
        mv_image_view view{};
        view.struct_size = sizeof(mv_image_view);
        view.format = page.format;
        view.width = page.size;
        view.height = page.size;
        view.stride = page.size * page.bpp;
        view.pixels = page.pixels.data();
        view.id = page.id;
        view.version = page.version;
        view.dirty_base_version = page.dirty_base_version;
        view.dirty = page.dirty;
        callback(&view, quads.data(), quads.size(), userdata);
        page.dirty_base_version = page.version;
        page.dirty = mv_irect{0, 0, 0, 0};
        quads.clear();
    };
    const mv_font &font = *L.font;
    const float pixel_size = font.size * scale;
    const bool subpixel = pixel_size < 48.0f;
    for (const Line &l : L.lines) {
        if (clip != nullptr) {
            const float top = origin.y + l.y;
            if (top + l.height < clip->y || top > clip->y + clip->height) {
                continue;
            }
        }
        const float baseline = (origin.y + l.baseline) * scale;
        for (const GlyphRun &run : l.runs) {
            const FontFace &ff = font.faces[static_cast<size_t>(run.face)];
            float pen = origin.x + run.x;
            for (const ShapedGlyph &g : run.glyphs) {
                if (g.glyph != kInvisibleGlyph) {
                    const float gx = (pen + g.x_offset) * scale;
                    const float gy = baseline - g.y_offset * scale;
                    float base = std::floor(gx);
                    uint8_t sub = 0;
                    if (subpixel) {
                        sub = static_cast<uint8_t>(std::clamp(
                            static_cast<int>((gx - base) * 4.0f + 0.5f), 0, 4));
                        if (sub == 4) {
                            base += 1.0f;
                            sub = 0;
                        }
                    } else {
                        base = std::round(gx);
                    }
                    const GlyphEntry &entry =
                        atlas.get(ff, g.glyph, pixel_size, sub, ctx.antialias, ctx.library);
                    if (entry.page >= 0) {
                        if (entry.page != current_page) {
                            flush();
                            current_page = entry.page;
                        }
                        mv_image_quad q;
                        q.dst_x = static_cast<int32_t>(base) + entry.left;
                        q.dst_y = static_cast<int32_t>(std::lround(gy)) - entry.top;
                        q.src_x = entry.x;
                        q.src_y = entry.y;
                        q.width = entry.width;
                        q.height = entry.height;
                        quads.push_back(q);
                    }
                }
                pen += g.advance;
            }
        }
    }
    flush();
    return MV_OK;
}

} // namespace miyov::text
