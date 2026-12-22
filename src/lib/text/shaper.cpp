// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-text: paragraph layout.
//
// For each paragraph (text between newlines):
//   1. Bidi levels (SheenBidi, UAX #9) with the requested base direction.
//   2. Itemization by grapheme cluster: bidi level, script (common and
//      inherited characters take their neighbours' script) and font face
//      (fonts.cpp: first face of the chain covering the cluster, else a
//      system fallback).
//   3. Each item is shaped with HarfBuzz, with the whole paragraph as
//      context.
//   4. Greedy line breaking at UAX #14 opportunities (libunibreak) using
//      the shaped advances; whitespace at a line end hangs; a cluster wider
//      than the line breaks at grapheme boundaries.
//   5. Each line is reordered visually (SheenBidi lines apply rule L1 to
//      trailing whitespace); items cut by a line edge or a level change are
//      shaped again, so ligatures and joining are correct at line edges.
//   6. Caret units (graphemes, ligature parts) are recorded per line for
//      hit testing, carets and selections; then lines are aligned.

#include "text_impl.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>

#include <SheenBidi/SheenBidi.h>

extern "C" {
#include <graphemebreak.h>
#include <linebreak.h>
#include <wordbreak.h>
}

namespace miyov::text {

namespace {

void init_unibreak() {
    static std::once_flag once;
    std::call_once(once, [] {
        init_linebreak();
        init_wordbreak();
        init_graphemebreak();
    });
}

struct Item {
    size_t start;
    size_t end;
    uint8_t level;
    hb_script_t script;
    int32_t face;
};

class ParagraphBuilder {
  public:
    ParagraphBuilder(mv_text_layout &layout, const std::vector<char> &line_breaks)
        : L_(layout), text_(layout.text), font_(*layout.font), lb_(line_breaks) {}

    void build(size_t ps, size_t pe, size_t next, uint32_t direction, float &y);

  private:
    void shape(size_t start, size_t end, uint8_t level, hb_script_t script, int32_t face,
               GlyphRun &out);
    void emit_line(SBParagraphRef para, size_t ls, size_t le, size_t next, bool hard, float &y);
    void add_units(Line &line, const GlyphRun &run);
    bool cluster_is_space(size_t gs) const;
    size_t next_grapheme(size_t i) const {
        ++i;
        while (i < text_.size() && L_.grapheme_start[i] == 0U) {
            ++i;
        }
        return i;
    }

    mv_text_layout &L_;
    const std::string &text_;
    mv_font &font_;
    const std::vector<char> &lb_;
    size_t ps_ = 0;
    size_t pe_ = 0;
    uint8_t para_level_ = 0;
    std::vector<Item> items_;
    std::vector<GlyphRun> shaped_; // one per item
    std::vector<float> advance_;   // per paragraph byte: advances of clusters starting there
};

// A skin-tone modifier (U+1F3FB..U+1F3FF) or hair component
// (U+1F9B0..U+1F9B3) belongs to the emoji before it, so it shapes with the
// face chosen for that base. A face without color emoji (no COLR font
// installed, or only a monochrome emoji font) usually lacks these, and
// HarfBuzz would draw .notdef: an empty box after the emoji. Turn such a
// component into U+200B ZERO WIDTH SPACE, which HarfBuzz hides like any
// default-ignorable character, so the base emoji shows alone. Cluster
// values stay, so carets, selection and hit-testing still treat the whole
// sequence as one grapheme.
void fold_missing_emoji_components(hb_buffer_t *b, const FontFace &ff) {
    unsigned int count = 0;
    hb_glyph_info_t *info = hb_buffer_get_glyph_infos(b, &count);
    for (unsigned int i = 0; i < count; ++i) {
        const uint32_t cp = info[i].codepoint;
        const bool modifier = cp >= 0x1F3FBU && cp <= 0x1F3FFU;
        const bool hair = cp >= 0x1F9B0U && cp <= 0x1F9B3U;
        if ((modifier || hair) && !ff.face->has_codepoint(cp)) {
            info[i].codepoint = 0x200BU;
        }
    }
}

bool ParagraphBuilder::cluster_is_space(size_t gs) const {
    size_t len = 1;
    const uint32_t cp = decode_utf8(text_.data(), text_.size(), gs, &len);
    return is_space(cp);
}

void ParagraphBuilder::shape(size_t start, size_t end, uint8_t level, hb_script_t script,
                             int32_t face, GlyphRun &out) {
    out.start = start;
    out.end = end;
    out.level = level;
    out.face = face;
    out.script = static_cast<uint32_t>(script);
    out.glyphs.clear();
    out.width = 0.0f;
    if (start >= end) {
        return;
    }
    FontFace &ff = font_.faces[static_cast<size_t>(face)];
    hb_buffer_t *b = L_.context->buffer;
    hb_buffer_clear_contents(b);
    hb_buffer_add_utf8(b, text_.data() + ps_, static_cast<int>(pe_ - ps_),
                       static_cast<unsigned int>(start - ps_), static_cast<int>(end - start));
    fold_missing_emoji_components(b, ff);
    hb_buffer_set_direction(b, (level & 1U) != 0U ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
    hb_buffer_set_script(b, script);
    hb_buffer_set_language(b, hb_language_get_default());
    hb_buffer_set_cluster_level(b, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_GRAPHEMES);
    unsigned int flags = HB_BUFFER_FLAG_DEFAULT;
    if (start == ps_) {
        flags |= HB_BUFFER_FLAG_BOT;
    }
    if (end == pe_) {
        flags |= HB_BUFFER_FLAG_EOT;
    }
    hb_buffer_set_flags(b, static_cast<hb_buffer_flags_t>(flags));
    hb_shape(ff.hb, b, nullptr, 0);
    unsigned int count = 0;
    const hb_glyph_info_t *info = hb_buffer_get_glyph_infos(b, &count);
    const hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(b, &count);
    out.glyphs.resize(count);
    float space_advance = -1.0f;
    for (unsigned int i = 0; i < count; ++i) {
        ShapedGlyph &g = out.glyphs[i];
        g.glyph = info[i].codepoint;
        g.cluster = static_cast<uint32_t>(ps_ + info[i].cluster);
        g.advance = static_cast<float>(pos[i].x_advance) / 64.0f;
        g.x_offset = static_cast<float>(pos[i].x_offset) / 64.0f;
        g.y_offset = static_cast<float>(pos[i].y_offset) / 64.0f;
        g.unsafe_to_break = (hb_glyph_info_get_glyph_flags(&info[i]) &
                             HB_GLYPH_FLAG_UNSAFE_TO_BREAK) != 0U;
        const unsigned char c = static_cast<unsigned char>(text_[g.cluster]);
        if (c < 0x20U || c == 0x7FU) {
            // Controls draw nothing; a tab advances by four spaces.
            if (space_advance < 0.0f) {
                hb_codepoint_t space = 0;
                space_advance = hb_font_get_nominal_glyph(ff.hb, 0x20U, &space) != 0
                                    ? static_cast<float>(hb_font_get_glyph_h_advance(ff.hb, space)) /
                                          64.0f
                                    : font_.size * 0.25f;
            }
            g.glyph = kInvisibleGlyph;
            g.advance = c == '\t' ? space_advance * 4.0f : 0.0f;
            g.x_offset = 0.0f;
            g.y_offset = 0.0f;
        }
        out.width += g.advance;
    }
}

void ParagraphBuilder::add_units(Line &line, const GlyphRun &run) {
    // Distinct cluster starts in logical order give each cluster's byte range.
    std::vector<uint32_t> starts;
    starts.reserve(run.glyphs.size());
    for (const auto &g : run.glyphs) {
        starts.push_back(g.cluster);
    }
    std::sort(starts.begin(), starts.end());
    starts.erase(std::unique(starts.begin(), starts.end()), starts.end());
    auto cluster_end = [&](uint32_t c) -> size_t {
        auto it = std::upper_bound(starts.begin(), starts.end(), c);
        return it == starts.end() ? run.end : static_cast<size_t>(*it);
    };
    float x = run.x;
    size_t i = 0;
    while (i < run.glyphs.size()) {
        const uint32_t c = run.glyphs[i].cluster;
        float w = 0.0f;
        size_t j = i;
        while (j < run.glyphs.size() && run.glyphs[j].cluster == c) {
            w += run.glyphs[j].advance;
            ++j;
        }
        const size_t cs = c;
        const size_t ce = std::max(cluster_end(c), cs + 1);
        // Graphemes inside the cluster (ligatures) split its advance evenly.
        std::vector<size_t> bounds{cs};
        for (size_t k = cs + 1; k < ce; ++k) {
            if (L_.grapheme_start[k] != 0U) {
                bounds.push_back(k);
            }
        }
        bounds.push_back(ce);
        const size_t parts = bounds.size() - 1;
        const float part = parts > 0 ? w / static_cast<float>(parts) : w;
        for (size_t p = 0; p < parts; ++p) {
            // Visual left-to-right: logical order for LTR, reversed for RTL.
            const size_t logical = run.rtl() ? parts - 1 - p : p;
            CaretUnit u;
            u.start = bounds[logical];
            u.end = bounds[logical + 1];
            u.x0 = x + part * static_cast<float>(p);
            u.x1 = u.x0 + part;
            u.rtl = run.rtl();
            line.units.push_back(u);
        }
        x += w;
        i = j;
    }
}

void ParagraphBuilder::emit_line(SBParagraphRef para, size_t ls, size_t le, size_t next, bool hard,
                                 float &y) {
    Line line;
    line.start = ls;
    line.end = le;
    line.next = next;
    line.hard_break = hard;
    line.soft_wrapped = !hard;
    line.para_level = para_level_;
    const FontFace &primary = font_.faces.front();
    line.ascent = primary.ascent;
    line.descent = primary.descent;
    float gap = primary.line_gap;

    if (le > ls && para != nullptr) {
        SBLineRef sbline = SBParagraphCreateLine(para, ls - ps_, le - ls);
        if (sbline != nullptr) {
            const SBUInteger run_count = SBLineGetRunCount(sbline);
            const SBRun *runs = SBLineGetRunsPtr(sbline);
            for (SBUInteger r = 0; r < run_count; ++r) {
                const size_t a = ps_ + runs[r].offset;
                const size_t b = a + runs[r].length;
                const uint8_t level = runs[r].level;
                std::vector<GlyphRun> pieces;
                for (size_t k = 0; k < items_.size(); ++k) {
                    const Item &it = items_[k];
                    const size_t s = std::max(a, it.start);
                    const size_t e = std::min(b, it.end);
                    if (s >= e) {
                        continue;
                    }
                    GlyphRun piece;
                    if (s == it.start && e == it.end && level == it.level) {
                        piece = shaped_[k];
                    } else {
                        shape(s, e, level, it.script, it.face, piece);
                    }
                    pieces.push_back(std::move(piece));
                }
                if ((level & 1U) != 0U) {
                    std::reverse(pieces.begin(), pieces.end());
                }
                for (auto &p : pieces) {
                    line.runs.push_back(std::move(p));
                }
            }
            SBLineRelease(sbline);
        }
    }

    float x = 0.0f;
    for (auto &run : line.runs) {
        run.x = x;
        x += run.width;
        const FontFace &ff = font_.faces[static_cast<size_t>(run.face)];
        line.ascent = std::max(line.ascent, ff.ascent);
        line.descent = std::max(line.descent, ff.descent);
        gap = std::max(gap, ff.line_gap);
    }
    // Whitespace at the logical end of the line hangs past the edge.
    float trailing = 0.0f;
    for (size_t gs = le; gs > ls;) {
        size_t prev = gs - 1;
        while (prev > ls && L_.grapheme_start[prev] == 0U) {
            --prev;
        }
        if (!cluster_is_space(prev)) {
            break;
        }
        for (size_t k = prev; k < gs; ++k) {
            trailing += advance_[k - ps_];
        }
        gs = prev;
    }
    line.trailing_space = std::min(trailing, x);
    line.width = std::max(0.0f, x - line.trailing_space);
    for (const auto &run : line.runs) {
        add_units(line, run);
    }
    const float content = line.ascent + line.descent;
    line.height = (content + gap) * L_.line_spacing;
    line.y = y;
    line.baseline = y + (line.height - content) * 0.5f + line.ascent;
    y += line.height;
    L_.lines.push_back(std::move(line));
}

void ParagraphBuilder::build(size_t ps, size_t pe, size_t next, uint32_t direction, float &y) {
    ps_ = ps;
    pe_ = pe;
    items_.clear();
    shaped_.clear();
    para_level_ = direction == MV_TEXT_DIRECTION_RTL ? 1U : 0U;
    if (ps == pe) {
        emit_line(nullptr, ps, pe, next, true, y);
        return;
    }
    const size_t n = pe - ps;
    SBCodepointSequence seq{SBStringEncodingUTF8, const_cast<char *>(text_.data() + ps), n};
    SBAlgorithmRef algo = SBAlgorithmCreate(&seq);
    SBLevel base = SBLevelDefaultLTR;
    if (direction == MV_TEXT_DIRECTION_LTR) {
        base = 0;
    } else if (direction == MV_TEXT_DIRECTION_RTL) {
        base = 1;
    }
    SBParagraphRef para = algo != nullptr ? SBAlgorithmCreateParagraph(algo, 0, n, base) : nullptr;
    std::vector<uint8_t> levels(n, para_level_);
    if (para != nullptr) {
        para_level_ = SBParagraphGetBaseLevel(para);
        const SBUInteger got = std::min<SBUInteger>(SBParagraphGetLength(para), n);
        const SBLevel *lv = SBParagraphGetLevelsPtr(para);
        std::fill(levels.begin(), levels.end(), para_level_);
        std::copy(lv, lv + got, levels.begin());
    }

    // Itemize by grapheme cluster.
    hb_unicode_funcs_t *ufuncs = hb_unicode_funcs_get_default();
    struct Cluster {
        size_t start;
        size_t end;
        hb_script_t script;
    };
    std::vector<Cluster> clusters;
    for (size_t gs = ps; gs < pe;) {
        size_t ge = next_grapheme(gs);
        ge = std::min(ge, pe);
        size_t len = 1;
        const uint32_t cp = decode_utf8(text_.data(), text_.size(), gs, &len);
        clusters.push_back(Cluster{gs, ge, hb_unicode_script(ufuncs, cp)});
        gs = ge;
    }
    auto real = [](hb_script_t s) {
        return s != HB_SCRIPT_COMMON && s != HB_SCRIPT_INHERITED && s != HB_SCRIPT_UNKNOWN;
    };
    hb_script_t last = HB_SCRIPT_INVALID;
    for (auto &c : clusters) {
        if (real(c.script)) {
            last = c.script;
        } else if (last != HB_SCRIPT_INVALID) {
            c.script = last;
        }
    }
    last = HB_SCRIPT_INVALID;
    for (size_t k = clusters.size(); k-- > 0;) {
        if (real(clusters[k].script)) {
            last = clusters[k].script;
        } else if (last != HB_SCRIPT_INVALID) {
            clusters[k].script = last;
        } else {
            clusters[k].script = HB_SCRIPT_LATIN;
        }
    }
    int32_t current_face = -1;
    for (const auto &c : clusters) {
        const uint8_t level = levels[c.start - ps];
        const int32_t face = face_for_cluster(font_, text_, c.start, c.end, current_face);
        current_face = face;
        if (!items_.empty() && items_.back().level == level && items_.back().script == c.script &&
            items_.back().face == face) {
            items_.back().end = c.end;
        } else {
            items_.push_back(Item{c.start, c.end, level, c.script, face});
        }
    }
    shaped_.resize(items_.size());
    advance_.assign(n, 0.0f);
    for (size_t k = 0; k < items_.size(); ++k) {
        const Item &it = items_[k];
        shape(it.start, it.end, it.level, it.script, it.face, shaped_[k]);
        for (const auto &g : shaped_[k].glyphs) {
            advance_[g.cluster - ps] += g.advance;
        }
    }

    // Greedy line breaking.
    const float max_width = L_.max_width;
    size_t line_start = ps;
    float width = 0.0f;
    size_t last_break = 0;
    bool have_break = false;
    auto span_width = [&](size_t a, size_t b) {
        float w = 0.0f;
        for (size_t k = a; k < b; ++k) {
            w += advance_[k - ps];
        }
        return w;
    };
    for (const auto &c : clusters) {
        float cw = 0.0f;
        for (size_t k = c.start; k < c.end; ++k) {
            cw += advance_[k - ps];
        }
        if (max_width > 0.0f && width + cw > max_width && c.start > line_start &&
            !cluster_is_space(c.start)) {
            if (have_break && last_break > line_start) {
                emit_line(para, line_start, last_break, last_break, false, y);
                line_start = last_break;
                width = span_width(line_start, c.start);
            } else {
                emit_line(para, line_start, c.start, c.start, false, y);
                line_start = c.start;
                width = 0.0f;
            }
            have_break = false;
        }
        width += cw;
        if (c.end < pe) {
            const char brk = lb_[c.end - 1];
            if (brk == LINEBREAK_MUSTBREAK) {
                emit_line(para, line_start, c.end, c.end, true, y);
                line_start = c.end;
                width = 0.0f;
                have_break = false;
            } else if (brk == LINEBREAK_ALLOWBREAK) {
                last_break = c.end;
                have_break = true;
            }
        }
    }
    emit_line(para, line_start, pe, next, true, y);

    if (para != nullptr) {
        SBParagraphRelease(para);
    }
    if (algo != nullptr) {
        SBAlgorithmRelease(algo);
    }
}

// Paragraph separators: "\n", "\r\n", "\r", U+2029.
bool find_paragraph_end(const std::string &t, size_t from, size_t &content_end, size_t &next) {
    for (size_t i = from; i < t.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(t[i]);
        if (c == '\n') {
            content_end = i;
            next = i + 1;
            return true;
        }
        if (c == '\r') {
            content_end = i;
            next = (i + 1 < t.size() && t[i + 1] == '\n') ? i + 2 : i + 1;
            return true;
        }
        if (c == 0xE2U && i + 2 < t.size() && static_cast<unsigned char>(t[i + 1]) == 0x80U &&
            static_cast<unsigned char>(t[i + 2]) == 0xA9U) {
            content_end = i;
            next = i + 3;
            return true;
        }
    }
    content_end = t.size();
    next = t.size();
    return false;
}

} // namespace

void compute_graphemes(const std::string &text, std::vector<uint8_t> &out) {
    init_unibreak();
    out.assign(text.size() + 1, 0U);
    out[0] = 1U;
    out[text.size()] = 1U;
    if (text.empty()) {
        return;
    }
    std::vector<char> brks(text.size());
    set_graphemebreaks_utf8(reinterpret_cast<const utf8_t *>(text.data()), text.size(), "",
                            brks.data());
    for (size_t i = 0; i + 1 < text.size(); ++i) {
        if (brks[i] == GRAPHEMEBREAK_BREAK) {
            out[i + 1] = 1U;
        }
    }
    // "\r\n" is one grapheme.
    for (size_t i = 0; i + 1 < text.size(); ++i) {
        if (text[i] == '\r' && text[i + 1] == '\n') {
            out[i + 1] = 0U;
        }
    }
}

void compute_words(const std::string &text, std::vector<uint8_t> &out) {
    init_unibreak();
    out.assign(text.size() + 1, 0U);
    out[0] = 1U;
    out[text.size()] = 1U;
    if (text.empty()) {
        return;
    }
    std::vector<char> brks(text.size());
    set_wordbreaks_utf8(reinterpret_cast<const utf8_t *>(text.data()), text.size(), "",
                        brks.data());
    for (size_t i = 0; i + 1 < text.size(); ++i) {
        if (brks[i] == WORDBREAK_BREAK) {
            out[i + 1] = 1U;
        }
    }
}

mv_result build_layout(mv_text_layout &L, uint32_t direction) {
    init_unibreak();
    const std::string &t = L.text;
    compute_graphemes(t, L.grapheme_start);
    compute_words(t, L.word_break);
    std::vector<char> lb(t.size(), LINEBREAK_NOBREAK);
    if (!t.empty()) {
        set_linebreaks_utf8(reinterpret_cast<const utf8_t *>(t.data()), t.size(), "", lb.data());
    }
    ParagraphBuilder builder(L, lb);
    float y = 0.0f;
    size_t p = 0;
    for (;;) {
        size_t content_end = 0;
        size_t next = 0;
        const bool separator = find_paragraph_end(t, p, content_end, next);
        builder.build(p, content_end, next, direction, y);
        if (!separator) {
            break;
        }
        p = next;
        if (p >= t.size()) { // text ends with a separator: one more, empty line
            builder.build(t.size(), t.size(), t.size(), direction, y);
            break;
        }
    }

    float widest = 0.0f;
    for (const auto &line : L.lines) {
        widest = std::max(widest, line.width);
    }
    L.box_width = L.max_width > 0.0f ? L.max_width : widest;
    for (auto &line : L.lines) {
        const bool rtl = (line.para_level & 1U) != 0U;
        uint32_t align = L.align;
        if (align == MV_TEXT_ALIGN_START) {
            align = rtl ? MV_TEXT_ALIGN_RIGHT : MV_TEXT_ALIGN_LEFT;
        } else if (align == MV_TEXT_ALIGN_END) {
            align = rtl ? MV_TEXT_ALIGN_LEFT : MV_TEXT_ALIGN_RIGHT;
        }
        float shift = 0.0f;
        if (align == MV_TEXT_ALIGN_RIGHT) {
            shift = L.box_width - line.width;
        } else if (align == MV_TEXT_ALIGN_CENTER) {
            shift = (L.box_width - line.width) * 0.5f;
        }
        // Trailing whitespace sits at the visual left of RTL lines.
        const float origin = rtl ? shift - line.trailing_space : shift;
        line.x = shift;
        for (auto &run : line.runs) {
            run.x += origin;
        }
        for (auto &u : line.units) {
            u.x0 += origin;
            u.x1 += origin;
        }
    }
    mv_text_metrics &m = L.metrics;
    m.width = widest;
    m.height = L.lines.empty() ? 0.0f : L.lines.back().y + L.lines.back().height;
    m.ascent = L.lines.empty() ? 0.0f : L.lines.front().ascent;
    m.descent = L.lines.empty() ? 0.0f : L.lines.back().descent;
    m.line_gap = L.font->faces.front().line_gap;
    m.line_count = static_cast<uint32_t>(L.lines.size());
    return MV_OK;
}

} // namespace miyov::text
