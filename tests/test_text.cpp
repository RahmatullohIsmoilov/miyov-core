// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Links ONLY miyov-text (+ miyov-base): no window, no renderer. Uses the
// subset Noto fonts in tests/fonts so results do not depend on the
// machine's installed fonts (except the system fallback check, which is
// required only where MIYOV_TEST_REQUIRE_SYSTEM_FALLBACK=1, as in CI).

#include "mv_test.hpp"

#include <miyov/text.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#ifndef MIYOV_TEST_FONT_DIR
#error "MIYOV_TEST_FONT_DIR must point at tests/fonts"
#endif

namespace {

constexpr const char *kChain =
    "Miyov Sans, Miyov Arabic, Miyov Hebrew, Miyov Devanagari, Miyov CJK";

struct Fixture {
    mv_text_context *ctx = nullptr;
    mv_font *font = nullptr;

    Fixture() {
        MV_CHECK_EQ(mv_text_context_create(&ctx), MV_OK);
        const char *files[][2] = {{"Miyov Sans", "MiyovTestSans.ttf"},
                                  {"Miyov Arabic", "MiyovTestArabic.ttf"},
                                  {"Miyov Hebrew", "MiyovTestHebrew.ttf"},
                                  {"Miyov Devanagari", "MiyovTestDevanagari.ttf"},
                                  {"Miyov CJK", "MiyovTestCJK.otf"}};
        for (const auto &f : files) {
            const std::string path = std::string(MIYOV_TEST_FONT_DIR) + "/" + f[1];
            MV_CHECK_EQ(mv_font_register_file(ctx, f[0], path.c_str()), MV_OK);
        }
        font = make_font(kChain, 16.0f);
    }
    ~Fixture() {
        mv_font_destroy(font);
        mv_text_context_destroy(ctx);
    }
    Fixture(const Fixture &) = delete;
    Fixture &operator=(const Fixture &) = delete;

    mv_font *make_font(const char *family, float size) const {
        mv_font_desc fd{};
        fd.struct_size = sizeof(fd);
        fd.family = family;
        fd.size = size;
        fd.weight = MV_FONT_WEIGHT_REGULAR;
        mv_font *f = nullptr;
        MV_CHECK_EQ(mv_font_create(ctx, &fd, &f), MV_OK);
        return f;
    }

    mv_text_layout *layout(const std::string &text, float max_width = 0.0f,
                           uint32_t direction = MV_TEXT_DIRECTION_AUTO,
                           uint32_t align = MV_TEXT_ALIGN_START, mv_font *with = nullptr) const {
        mv_text_layout_desc d{};
        d.struct_size = sizeof(d);
        d.utf8 = text.data();
        d.utf8_length = text.size();
        d.font = with != nullptr ? with : font;
        d.max_width = max_width;
        d.direction = direction;
        d.align = align;
        mv_text_layout *l = nullptr;
        MV_CHECK_EQ(mv_text_layout_create(ctx, &d, &l), MV_OK);
        return l;
    }
};

mv_text_metrics metrics(const mv_text_layout *l) {
    mv_text_metrics m{};
    MV_CHECK_EQ(mv_text_layout_get_metrics(l, &m), MV_OK);
    return m;
}

mv_text_line line_at(const mv_text_layout *l, uint32_t i) {
    mv_text_line line{};
    MV_CHECK_EQ(mv_text_layout_get_line(l, i, &line), MV_OK);
    return line;
}

mv_rect caret(const mv_text_layout *l, size_t off) {
    mv_rect r{};
    MV_CHECK_EQ(mv_text_layout_caret_rect(l, off, &r), MV_OK);
    return r;
}

size_t hit(const mv_text_layout *l, float x, float y) {
    size_t off = 12345;
    MV_CHECK_EQ(mv_text_layout_hit_test(l, mv_point{x, y}, &off), MV_OK);
    return off;
}

size_t move(const mv_text_layout *l, size_t off, uint32_t motion) {
    size_t out = 12345;
    MV_CHECK_EQ(mv_text_layout_move_caret(l, off, motion, &out), MV_OK);
    return out;
}

std::vector<mv_rect> selection(const mv_text_layout *l, size_t a, size_t b) {
    size_t count = 0;
    mv_text_layout_selection_rects(l, a, b, nullptr, 0, &count);
    std::vector<mv_rect> rects(count);
    size_t again = 0;
    MV_CHECK_EQ(mv_text_layout_selection_rects(l, a, b, rects.data(), rects.size(), &again), MV_OK);
    MV_CHECK_EQ(again, count);
    return rects;
}

std::vector<size_t> graphemes(const std::string &t) {
    std::vector<size_t> out{0};
    for (size_t o = 0; o < t.size();) {
        o = mv_utf8_next_grapheme(t.data(), t.size(), o);
        out.push_back(o);
    }
    return out;
}

// Every grapheme boundary: caret -> hit test at the caret returns it.
void check_caret_round_trip(const mv_text_layout *l, const std::string &t) {
    for (size_t o : graphemes(t)) {
        const mv_rect r = caret(l, o);
        MV_CHECK(std::isfinite(r.x) && std::isfinite(r.y));
        MV_CHECK(r.height > 0.0f);
        const size_t back = hit(l, r.x, r.y + r.height * 0.5f);
        // At a bidi boundary two offsets share one x; either is right as
        // long as it shows the caret at the same place.
        if (back != o) {
            const mv_rect r2 = caret(l, back);
            if (std::fabs(r2.x - r.x) > 0.5f || std::fabs(r2.y - r.y) > 0.5f) {
                std::fprintf(stderr, "caret round trip: offset %zu (x=%.2f y=%.2f) -> %zu (x=%.2f)\n",
                             o, r.x, r.y, back, r2.x);
                MV_CHECK(false);
            }
        }
    }
}

void test_api_validation(Fixture &f) {
    mv_font_desc fd{};
    fd.struct_size = sizeof(fd);
    fd.size = 0.0f;
    mv_font *font = nullptr;
    MV_CHECK_EQ(mv_font_create(f.ctx, &fd, &font), MV_ERROR_INVALID_ARGUMENT);
    fd.size = NAN;
    MV_CHECK_EQ(mv_font_create(f.ctx, &fd, &font), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK(font == nullptr);
    const unsigned char junk[4] = {0, 1, 0, 0};
    MV_CHECK_EQ(mv_font_register_memory(f.ctx, "Junk", junk, sizeof(junk)), MV_OK);
    MV_CHECK_EQ(mv_font_register_memory(f.ctx, "junk", junk, sizeof(junk)), MV_ERROR_ALREADY_EXISTS);
    MV_CHECK_EQ(mv_font_register_file(f.ctx, "Miyov Sans", "/x.ttf"), MV_ERROR_ALREADY_EXISTS);
    // A broken registered font is skipped; the chain continues.
    mv_font *ok = f.make_font("Junk, Miyov Sans", 12.0f);
    char name[64];
    MV_CHECK(mv_font_get_face_family(ok, 0, name, sizeof(name)) > 0);
    MV_CHECK(std::strcmp(name, "Miyov Sans") == 0);
    MV_CHECK_EQ(mv_font_get_face_family(ok, 99, name, sizeof(name)), 0U);
    // Prefetch reads the chain's files (Miyov Sans is a registered file);
    // its effect is checked by bench_widget_pack.cold_fonts.
    MV_CHECK_EQ(mv_font_prefetch(ok), MV_OK);
    MV_CHECK_EQ(mv_font_prefetch(ok), MV_OK);
    MV_CHECK_EQ(mv_font_prefetch(nullptr), MV_ERROR_INVALID_ARGUMENT);
    mv_font_destroy(ok);

    MV_CHECK_EQ(mv_text_context_set_antialias(f.ctx, 7U), MV_ERROR_INVALID_ARGUMENT);
    mv_text_layout_desc d{};
    d.struct_size = sizeof(d);
    d.font = f.font;
    d.utf8 = nullptr;
    d.utf8_length = 3;
    mv_text_layout *l = nullptr;
    MV_CHECK_EQ(mv_text_layout_create(f.ctx, &d, &l), MV_ERROR_INVALID_ARGUMENT);
    d.utf8_length = 0;
    d.direction = 9;
    MV_CHECK_EQ(mv_text_layout_create(f.ctx, &d, &l), MV_ERROR_INVALID_ARGUMENT);
    d.direction = 0;
    MV_CHECK_EQ(mv_text_layout_create(f.ctx, &d, &l), MV_OK); // empty text
    MV_CHECK_EQ(metrics(l).line_count, 1U);
    MV_CHECK(metrics(l).height > 0.0f);
    MV_CHECK_EQ(hit(l, 50.0f, 50.0f), 0U);
    MV_CHECK_EQ(move(l, 0, MV_CARET_NEXT_CHAR), 0U);
    MV_CHECK_EQ(mv_text_layout_move_caret(l, 0, 99U, nullptr), MV_ERROR_INVALID_ARGUMENT);
    mv_text_layout_destroy(l);

    mv_font_metrics fm{};
    MV_CHECK_EQ(mv_font_get_metrics(f.font, &fm), MV_OK);
    MV_CHECK(fm.ascent > 10.0f && fm.ascent < 20.0f);
    MV_CHECK(fm.descent > 2.0f && fm.descent < 8.0f);
    MV_CHECK(std::fabs(fm.line_height - (fm.ascent + fm.descent + fm.line_gap)) < 0.01f);
}

void test_latin_single_line(Fixture &f) {
    const std::string t = "Hello, world";
    mv_text_layout *l = f.layout(t);
    const mv_text_metrics m = metrics(l);
    MV_CHECK_EQ(m.line_count, 1U);
    MV_CHECK(m.width > 60.0f && m.width < 120.0f);
    MV_CHECK(std::fabs(caret(l, 0).x) < 0.01f);
    MV_CHECK(std::fabs(caret(l, t.size()).x - m.width) < 0.01f);
    // Carets advance monotonically left to right.
    float prev = -1.0f;
    for (size_t o : graphemes(t)) {
        const float x = caret(l, o).x;
        MV_CHECK(x > prev);
        prev = x;
    }
    check_caret_round_trip(l, t);
    MV_CHECK_EQ(hit(l, -50.0f, -50.0f), 0U);
    MV_CHECK_EQ(hit(l, 1000.0f, 5.0f), t.size());
    MV_CHECK_EQ(hit(l, 1000.0f, 1000.0f), t.size());
    // A selection of the middle is one rectangle between the two carets.
    const auto rects = selection(l, 2, 7);
    MV_CHECK_EQ(rects.size(), 1U);
    if (rects.size() == 1U) {
        MV_CHECK(std::fabs(rects[0].x - caret(l, 2).x) < 0.01f);
        MV_CHECK(std::fabs(rects[0].x + rects[0].width - caret(l, 7).x) < 0.01f);
    }
    MV_CHECK(selection(l, 5, 5).empty());
    // A wider font size scales the line.
    mv_font *big = f.make_font(kChain, 32.0f);
    mv_text_layout *l2 = f.layout(t, 0.0f, MV_TEXT_DIRECTION_AUTO, MV_TEXT_ALIGN_START, big);
    MV_CHECK(std::fabs(metrics(l2).width - 2.0f * m.width) < 1.0f);
    mv_text_layout_destroy(l2);
    mv_font_destroy(big);
    mv_text_layout_destroy(l);
}

void test_wrapping(Fixture &f) {
    const std::string t = "The quick brown fox jumps over the lazy dog and keeps running far "
                          "beyond the edge of the line.\n\nSecond paragraph.\n";
    const float width = 180.0f;
    mv_text_layout *l = f.layout(t, width);
    const mv_text_metrics m = metrics(l);
    MV_CHECK(m.line_count >= 6U);
    MV_CHECK(m.width <= width);
    size_t expected_start = 0;
    float y = 0.0f;
    uint32_t empty_lines = 0;
    for (uint32_t i = 0; i < m.line_count; ++i) {
        const mv_text_line line = line_at(l, i);
        MV_CHECK(line.width <= width + 0.01f);
        MV_CHECK(line.byte_start >= expected_start);
        MV_CHECK(line.byte_start <= line.byte_end);
        MV_CHECK(std::fabs(line.y - y) < 0.01f);
        MV_CHECK(line.baseline > line.y && line.baseline < line.y + line.height);
        if (line.byte_end > line.byte_start) {
            MV_CHECK(t[line.byte_start] != ' '); // spaces hang at the end of the line before
        } else {
            ++empty_lines;
        }
        y += line.height;
        expected_start = line.byte_end;
    }
    MV_CHECK(std::fabs(m.height - y) < 0.01f);
    // "\n\n" makes one empty line and the final "\n" one more.
    MV_CHECK_EQ(empty_lines, 2U);
    const mv_text_line last = line_at(l, m.line_count - 1);
    MV_CHECK_EQ(last.byte_start, t.size());
    MV_CHECK_EQ(caret(l, t.size()).y, last.y);
    check_caret_round_trip(l, t);

    // Caret motion across lines.
    const mv_text_line l0 = line_at(l, 0);
    const mv_text_line l1 = line_at(l, 1);
    const size_t down = move(l, 4, MV_CARET_LINE_DOWN);
    MV_CHECK(down >= l1.byte_start && down <= l1.byte_end);
    MV_CHECK(std::fabs(caret(l, down).x - caret(l, 4).x) < 12.0f);
    const size_t up = move(l, down, MV_CARET_LINE_UP);
    MV_CHECK(up <= l0.byte_end && std::fabs(caret(l, up).x - caret(l, 4).x) < 12.0f);
    MV_CHECK_EQ(move(l, 4, MV_CARET_LINE_START), 0U);
    const size_t end0 = move(l, 4, MV_CARET_LINE_END);
    MV_CHECK(end0 < l1.byte_start && end0 >= l0.byte_end - 1);
    MV_CHECK_EQ(caret(l, end0).y, l0.y); // stays on line 0, not the next line
    MV_CHECK_EQ(move(l, 0, MV_CARET_LINE_UP), 0U);
    MV_CHECK_EQ(move(l, t.size(), MV_CARET_LINE_DOWN), t.size());
    // A wrapped line's end offset shows at the start of the next line.
    MV_CHECK_EQ(caret(l, l1.byte_start).y, l1.y);
    // Clicking past the end of a wrapped line stays on that line.
    const size_t past = hit(l, width + 50.0f, l0.y + 2.0f);
    MV_CHECK_EQ(caret(l, past).y, l0.y);

    // Selection over three lines: at least one rect per line, in order.
    const mv_text_line l2 = line_at(l, 2);
    const auto rects = selection(l, 4, l2.byte_start + 3);
    MV_CHECK(rects.size() >= 3U);
    for (size_t i = 1; i < rects.size(); ++i) {
        MV_CHECK(rects[i].y >= rects[i - 1].y);
    }
    // Words.
    MV_CHECK_EQ(move(l, 0, MV_CARET_NEXT_WORD), 3U);  // "The|"
    MV_CHECK_EQ(move(l, 3, MV_CARET_NEXT_WORD), 9U);  // " quick|"
    MV_CHECK_EQ(move(l, 9, MV_CARET_PREV_WORD), 4U);  // "|quick"
    MV_CHECK_EQ(move(l, 4, MV_CARET_PREV_WORD), 0U);
    mv_text_layout_destroy(l);

    // Alignment inside the wrap width.
    mv_text_layout *c = f.layout("centered", 300.0f, MV_TEXT_DIRECTION_LTR, MV_TEXT_ALIGN_CENTER);
    const mv_text_line cl = line_at(c, 0);
    MV_CHECK(std::fabs(cl.x - (300.0f - cl.width) * 0.5f) < 0.01f);
    mv_text_layout_destroy(c);
    mv_text_layout *r = f.layout("right", 300.0f, MV_TEXT_DIRECTION_LTR, MV_TEXT_ALIGN_RIGHT);
    const mv_text_line rl = line_at(r, 0);
    MV_CHECK(std::fabs(rl.x + rl.width - 300.0f) < 0.01f);
    mv_text_layout_destroy(r);

    // An unbreakable word longer than the line breaks between graphemes.
    const std::string longword(80, 'W');
    mv_text_layout *w = f.layout(longword, 100.0f);
    MV_CHECK(metrics(w).line_count > 3U);
    for (uint32_t i = 0; i < metrics(w).line_count; ++i) {
        MV_CHECK(line_at(w, i).width <= 100.0f + 0.01f);
        MV_CHECK(line_at(w, i).byte_end > line_at(w, i).byte_start);
    }
    mv_text_layout_destroy(w);
}

void test_rtl_and_bidi(Fixture &f) {
    // Arabic, auto direction -> RTL paragraph, right aligned.
    const std::string ar = "مرحبا بالعالم";
    mv_text_layout *l = f.layout(ar, 300.0f);
    const mv_text_line line = line_at(l, 0);
    MV_CHECK_EQ(line.direction, static_cast<uint32_t>(MV_TEXT_DIRECTION_RTL));
    MV_CHECK(std::fabs(line.x + line.width - 300.0f) < 0.01f);
    // The first character is at the right; carets move right to left.
    MV_CHECK(std::fabs(caret(l, 0).x - 300.0f) < 0.01f);
    float prev = 1.0e9f;
    for (size_t o : graphemes(ar)) {
        const float x = caret(l, o).x;
        MV_CHECK(x < prev);
        prev = x;
    }
    check_caret_round_trip(l, ar);
    // Visual right from the start of an RTL line goes nowhere on this line;
    // visual left moves logically forward.
    MV_CHECK_EQ(move(l, 0, MV_CARET_VISUAL_LEFT), mv_utf8_next_grapheme(ar.data(), ar.size(), 0));
    mv_text_layout_destroy(l);

    // Arabic joining: lam + alef form one ligature, narrower than the two
    // isolated letters.
    mv_text_layout *lam = f.layout("ل");
    mv_text_layout *alef = f.layout("ا");
    mv_text_layout *lamalef = f.layout("لا");
    MV_CHECK(metrics(lamalef).width < metrics(lam).width + metrics(alef).width - 0.5f);
    // The ligature still has two caret positions inside (split evenly).
    const float mid = caret(lamalef, 2).x;
    MV_CHECK(mid > 0.1f && mid < metrics(lamalef).width - 0.1f);
    mv_text_layout_destroy(lam);
    mv_text_layout_destroy(alef);
    mv_text_layout_destroy(lamalef);

    // Mixed: an LTR paragraph with an embedded Hebrew phrase. Selecting from
    // the Latin word into the Hebrew one gives two separate rectangles.
    const std::string mixed = "abc שלום עולם def";
    mv_text_layout *m = f.layout(mixed, 0.0f, MV_TEXT_DIRECTION_LTR);
    MV_CHECK_EQ(line_at(m, 0).direction, static_cast<uint32_t>(MV_TEXT_DIRECTION_LTR));
    check_caret_round_trip(m, mixed);
    const size_t heb = mixed.find("שלום");
    const auto rects = selection(m, 1, heb + 4); // "bc " + first two Hebrew letters
    MV_CHECK_EQ(rects.size(), 2U);
    // Hebrew letters run right to left: the first letter is right of the second.
    MV_CHECK(caret(m, heb).x > caret(m, heb + 2).x);
    // Visual motion walks the screen, not the logical order.
    float x = caret(m, 0).x;
    size_t o = 0;
    for (int steps = 0; steps < 40 && o < mixed.size(); ++steps) {
        const size_t n = move(m, o, MV_CARET_VISUAL_RIGHT);
        if (n == o) {
            break;
        }
        const float nx = caret(m, n).x;
        MV_CHECK(nx > x);
        x = nx;
        o = n;
    }
    MV_CHECK(x >= metrics(m).width - 0.5f);
    mv_text_layout_destroy(m);

    // An RTL paragraph with numbers and an English word.
    const std::string ar2 = "العدد 2026 مع MiyovUI هنا";
    mv_text_layout *a2 = f.layout(ar2, 0.0f);
    MV_CHECK_EQ(line_at(a2, 0).direction, static_cast<uint32_t>(MV_TEXT_DIRECTION_RTL));
    const size_t num = ar2.find("2026");
    // Digits keep left-to-right order inside the RTL line.
    MV_CHECK(caret(a2, num).x < caret(a2, num + 2).x);
    check_caret_round_trip(a2, ar2);
    mv_text_layout_destroy(a2);

    // Forced LTR base direction on Arabic text.
    mv_text_layout *forced = f.layout(ar, 300.0f, MV_TEXT_DIRECTION_LTR);
    MV_CHECK_EQ(line_at(forced, 0).direction, static_cast<uint32_t>(MV_TEXT_DIRECTION_LTR));
    MV_CHECK(std::fabs(line_at(forced, 0).x) < 0.01f);
    mv_text_layout_destroy(forced);
}

void test_cjk_and_complex(Fixture &f) {
    // CJK wraps between ideographs with no spaces.
    const std::string zh = "这一段中文用来测试汉字的换行规则、标点符号的处理以及在长文档中滚动和编辑时的排版速度。";
    mv_text_layout *l = f.layout(zh, 150.0f);
    const mv_text_metrics m = metrics(l);
    MV_CHECK(m.line_count >= 4U);
    for (uint32_t i = 0; i < m.line_count; ++i) {
        const mv_text_line line = line_at(l, i);
        MV_CHECK(line.width <= 150.0f + 0.01f);
        // No line starts with closing punctuation (UAX #14 class CL).
        if (line.byte_start > 0) {
            MV_CHECK(zh.compare(line.byte_start, 3, "、") != 0);
            MV_CHECK(zh.compare(line.byte_start, 3, "。") != 0);
        }
    }
    check_caret_round_trip(l, zh);
    // Each ideograph is one em wide in this font.
    MV_CHECK(std::fabs(caret(l, 3).x - caret(l, 0).x - 16.0f) < 0.5f);
    mv_text_layout_destroy(l);

    // Japanese and Korean go through the same face.
    const std::string jk = "日本語のテキストと한국어 텍스트";
    mv_text_layout *j = f.layout(jk, 0.0f);
    MV_CHECK_EQ(metrics(j).line_count, 1U);
    check_caret_round_trip(j, jk);
    mv_text_layout_destroy(j);

    // Devanagari: a conjunct with a vowel sign is one grapheme (GB9c).
    const std::string ksha = "क्षि";
    MV_CHECK_EQ(mv_utf8_next_grapheme(ksha.data(), ksha.size(), 0), ksha.size());
    const std::string hi = "यह अनुच्छेद हिन्दी में लिखा गया है";
    mv_text_layout *h = f.layout(hi, 120.0f);
    MV_CHECK(metrics(h).line_count >= 2U);
    check_caret_round_trip(h, hi);
    mv_text_layout_destroy(h);

    // Grapheme helpers: emoji ZWJ sequence, combining marks, flags, CRLF.
    const std::string zwj = "\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x92\xBB"; // woman technologist
    MV_CHECK_EQ(mv_utf8_next_grapheme(zwj.data(), zwj.size(), 0), zwj.size());
    MV_CHECK_EQ(mv_utf8_prev_grapheme(zwj.data(), zwj.size(), zwj.size()), 0U);
    const std::string e_acute = "e\xCC\x81x"; // e + combining acute
    MV_CHECK_EQ(mv_utf8_next_grapheme(e_acute.data(), e_acute.size(), 0), 3U);
    const std::string flags = "\xF0\x9F\x87\xBA\xF0\x9F\x87\xBF\xF0\x9F\x87\xAF\xF0\x9F\x87\xB5";
    MV_CHECK_EQ(mv_utf8_next_grapheme(flags.data(), flags.size(), 0), 8U);
    const std::string crlf = "a\r\nb";
    MV_CHECK_EQ(mv_utf8_next_grapheme(crlf.data(), crlf.size(), 1), 3U);
    MV_CHECK_EQ(mv_utf8_next_grapheme(crlf.data(), crlf.size(), 4), 4U);
    MV_CHECK_EQ(mv_utf8_prev_grapheme(crlf.data(), crlf.size(), 0), 0U);

    // Common-script text takes a shortcut past the segmenter, one code point
    // at a time; a mark or joiner that follows must still join the cluster.
    const std::string plain = "a\xD0\xB6\xE4\xB8\xAD\xE2\x80\x94\xCE\xA9 "; // a ж 中 — Ω space
    const size_t plain_ends[] = {1U, 3U, 6U, 9U, 11U, 12U};
    size_t at = 0;
    for (size_t end : plain_ends) {
        MV_CHECK_EQ(mv_utf8_next_grapheme(plain.data(), plain.size(), at), end);
        at = end;
    }
    struct Joined {
        const char *text;
        size_t cluster;
    };
    const Joined joined[] = {
        {"\xD0\xB4\xD2\x83x", 4U},         // Cyrillic + combining titlo (U+0483)
        {"\xE3\x81\x8B\xE3\x82\x99x", 6U}, // hiragana + voiced sound mark (U+3099)
        {"\xE4\xB8\xAD\xEF\xB8\x8Fx", 6U}, // ideograph + variation selector 16
        {"\xD0\xB6\xE2\x80\x8Dx", 5U},     // Cyrillic + zero width joiner
        {"\xC3\xA9\xCC\x81x", 4U},         // precomposed e acute + combining acute
        {"a\xE3\x80\xAAx", 4U},            // ASCII + ideographic tone mark (U+302A)
    };
    for (const Joined &jc : joined) {
        const std::string t = jc.text;
        MV_CHECK_EQ(mv_utf8_next_grapheme(t.data(), t.size(), 0), jc.cluster);
    }
    const std::string cyr_crlf = "\xD0\xB6\r\n";
    MV_CHECK_EQ(mv_utf8_next_grapheme(cyr_crlf.data(), cyr_crlf.size(), 0), 2U);
    MV_CHECK_EQ(mv_utf8_next_grapheme(cyr_crlf.data(), cyr_crlf.size(), 2), 4U);

    // CRLF and lone CR are line separators; the caret never lands inside.
    mv_text_layout *cr = f.layout(crlf);
    MV_CHECK_EQ(metrics(cr).line_count, 2U);
    MV_CHECK_EQ(move(cr, 1, MV_CARET_NEXT_CHAR), 3U);
    MV_CHECK_EQ(move(cr, 3, MV_CARET_PREV_CHAR), 1U);
    mv_text_layout_destroy(cr);
}

void test_invalid_utf8(Fixture &f) {
    const std::string bad = std::string("ok \xFF\xFE ") + "\xE4\xBD" + " end \xC0\x80";
    mv_text_layout *l = f.layout(bad, 60.0f);
    MV_CHECK(metrics(l).line_count >= 1U);
    for (size_t o = 0; o <= bad.size(); ++o) { // every offset, even mid-sequence
        const mv_rect r = caret(l, o);
        MV_CHECK(std::isfinite(r.x));
        size_t n = move(l, o, MV_CARET_NEXT_CHAR);
        MV_CHECK(n <= bad.size());
        n = move(l, o, MV_CARET_VISUAL_RIGHT);
        MV_CHECK(n <= bad.size());
    }
    (void)selection(l, 0, bad.size());
    mv_text_layout_destroy(l);
}

void test_multiscript_document(Fixture &f) {
    std::ifstream in(std::string(MIYOV_TEST_DATA_DIR) + "/multiscript.txt", std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string doc = ss.str();
    MV_CHECK(doc.size() > 1000U);
    mv_font *font = f.make_font(kChain, 16.0f);
    for (float width : {120.0f, 333.0f, 800.0f}) {
        mv_text_layout *l = f.layout(doc, width, MV_TEXT_DIRECTION_AUTO, MV_TEXT_ALIGN_START, font);
        const mv_text_metrics m = metrics(l);
        MV_CHECK(m.line_count > 10U);
        MV_CHECK(m.width <= width + 0.01f);
        size_t covered = 0;
        for (uint32_t i = 0; i < m.line_count; ++i) {
            const mv_text_line line = line_at(l, i);
            MV_CHECK(line.byte_start >= covered);
            covered = line.byte_end;
        }
        // Whole-document selection: every non-empty line has a rect.
        const auto rects = selection(l, 0, doc.size());
        MV_CHECK(rects.size() >= m.line_count - 1U);
        check_caret_round_trip(l, doc);
        // Drawing emits quads from the atlas only.
        struct Count {
            size_t quads = 0;
            size_t batches = 0;
            bool bad = false;
        } count;
        MV_CHECK_EQ(mv_text_layout_draw(
                        l, mv_point{10.0f, 20.0f}, 1.5f, nullptr,
                        [](const mv_image_view *v, const mv_image_quad *q, size_t n, void *u) {
                            auto *c = static_cast<Count *>(u);
                            c->quads += n;
                            ++c->batches;
                            for (size_t i = 0; i < n; ++i) {
                                if (q[i].src_x < 0 || q[i].src_y < 0 ||
                                    q[i].src_x + q[i].width > v->width ||
                                    q[i].src_y + q[i].height > v->height || v->id == 0 ||
                                    v->pixels == nullptr) {
                                    c->bad = true;
                                }
                            }
                        },
                        &count),
                    MV_OK);
        MV_CHECK(count.quads > doc.size() / 6);
        MV_CHECK(!count.bad);
        mv_text_layout_destroy(l);
    }
    // No system fallback was needed: the test fonts cover the document.
    MV_CHECK_EQ(mv_font_get_face_family(font, 5, nullptr, 0), 0U);
    mv_font_destroy(font);
}

void test_atlas_and_trim(Fixture &f) {
    mv_text_layout *l = f.layout("Atlas glyphs 文字 عربي");
    mv_rect clip{0.0f, 0.0f, 1000.0f, 1000.0f};
    struct Seen {
        uint64_t id = 0;
        uint64_t version = 0;
        mv_irect dirty{};
        uint64_t base = 0;
        uint32_t format = 99;
        int nonzero = 0;
    } seen;
    auto cb = [](const mv_image_view *v, const mv_image_quad *q, size_t n, void *u) {
        auto *s = static_cast<Seen *>(u);
        s->id = v->id;
        s->version = v->version;
        s->dirty = v->dirty;
        s->base = v->dirty_base_version;
        s->format = v->format;
        for (size_t i = 0; i < n; ++i) {
            for (int32_t y = 0; y < q[i].height; ++y) {
                for (int32_t x = 0; x < q[i].width; ++x) {
                    const size_t bpp = v->format == MV_PIXEL_A8 ? 1U : 4U;
                    if (v->pixels[static_cast<size_t>(q[i].src_y + y) * v->stride +
                                  static_cast<size_t>(q[i].src_x + x) * bpp] != 0) {
                        ++s->nonzero;
                    }
                }
            }
        }
    };
    MV_CHECK_EQ(mv_text_layout_draw(l, mv_point{0, 0}, 1.0f, &clip, cb, &seen), MV_OK);
    MV_CHECK(seen.id != 0);
    MV_CHECK_EQ(seen.format, static_cast<uint32_t>(MV_PIXEL_A8));
    MV_CHECK(seen.nonzero > 100);
    MV_CHECK(seen.dirty.width > 0);
    // Drawing again rasterizes nothing new: same version, empty dirty rect.
    mv_text_stats st{};
    st.struct_size = sizeof(st);
    mv_text_context_get_stats(f.ctx, &st);
    const uint64_t rasterized = st.glyphs_rasterized;
    const uint64_t version = seen.version;
    MV_CHECK_EQ(mv_text_layout_draw(l, mv_point{0, 0}, 1.0f, &clip, cb, &seen), MV_OK);
    mv_text_context_get_stats(f.ctx, &st);
    MV_CHECK_EQ(st.glyphs_rasterized, rasterized);
    MV_CHECK_EQ(seen.version, version);
    MV_CHECK_EQ(seen.base, version);
    MV_CHECK_EQ(seen.dirty.width, 0);
    // A clip that misses every line emits nothing.
    mv_rect away{0.0f, 5000.0f, 10.0f, 10.0f};
    seen.id = 0;
    MV_CHECK_EQ(mv_text_layout_draw(l, mv_point{0, 0}, 1.0f, &away, cb, &seen), MV_OK);
    MV_CHECK_EQ(seen.id, 0U);
    // Subpixel mode switches to LCD pages.
    MV_CHECK_EQ(mv_text_context_set_antialias(f.ctx, MV_TEXT_AA_SUBPIXEL), MV_OK);
    MV_CHECK_EQ(mv_text_layout_draw(l, mv_point{0, 0}, 2.0f, nullptr, cb, &seen), MV_OK);
    MV_CHECK_EQ(seen.format, static_cast<uint32_t>(MV_PIXEL_LCD_RGBA));
    MV_CHECK_EQ(mv_text_context_set_antialias(f.ctx, MV_TEXT_AA_NONE), MV_OK);
    MV_CHECK_EQ(mv_text_layout_draw(l, mv_point{0, 0}, 1.0f, nullptr, cb, &seen), MV_OK);
    MV_CHECK_EQ(mv_text_context_set_antialias(f.ctx, MV_TEXT_AA_GRAYSCALE), MV_OK);
    // Trim drops the atlas; layouts keep working.
    MV_CHECK_EQ(mv_text_context_trim(f.ctx), MV_OK);
    mv_text_context_get_stats(f.ctx, &st);
    MV_CHECK_EQ(st.atlas_bytes, 0U);
    MV_CHECK_EQ(st.glyphs_cached, 0U);
    MV_CHECK_EQ(mv_text_layout_draw(l, mv_point{0, 0}, 1.0f, nullptr, cb, &seen), MV_OK);
    mv_text_context_get_stats(f.ctx, &st);
    MV_CHECK(st.glyphs_cached > 0U);
    MV_CHECK(st.atlas_bytes <= 4U * 1024U * 1024U);
    mv_text_layout_destroy(l);

    // Synthetic bold and italic of a face that has neither.
    mv_font_desc fd{};
    fd.struct_size = sizeof(fd);
    fd.family = "Miyov Sans";
    fd.size = 16.0f;
    fd.weight = MV_FONT_WEIGHT_BOLD;
    fd.italic = true;
    mv_font *bold = nullptr;
    MV_CHECK_EQ(mv_font_create(f.ctx, &fd, &bold), MV_OK);
    mv_text_layout *regular = f.layout("Bold text");
    mv_text_layout *b = f.layout("Bold text", 0.0f, 0, 0, bold);
    MV_CHECK(metrics(b).width > metrics(regular).width);
    MV_CHECK_EQ(mv_text_layout_draw(b, mv_point{0, 0}, 1.0f, nullptr, cb, &seen), MV_OK);
    mv_text_layout_destroy(b);
    mv_text_layout_destroy(regular);
    mv_font_destroy(bold);
}

void test_system_fallback(Fixture &f) {
    const bool required = mv_test::test_env("MIYOV_TEST_REQUIRE_SYSTEM_FALLBACK") == "1";
    // Only the Latin test font in the chain: Chinese needs a system font.
    mv_font *latin = f.make_font("Miyov Sans", 16.0f);
    mv_text_layout *l = f.layout("Latin 汉字 text", 0.0f, 0, 0, latin);
    char name[128] = {0};
    const size_t n = mv_font_get_face_family(latin, 1, name, sizeof(name));
    if (n == 0) {
        std::printf("note: no system font for CJK found%s\n", required ? "" : " (not required)");
        MV_CHECK(!required);
    } else {
        std::printf("system fallback for CJK: %s\n", name);
    }
    check_caret_round_trip(l, "Latin 汉字 text");
    mv_text_layout_destroy(l);
    mv_font_destroy(latin);
    // A system family by generic name.
    mv_font *generic = nullptr;
    mv_font_desc fd{};
    fd.struct_size = sizeof(fd);
    fd.family = "sans-serif";
    fd.size = 14.0f;
    const mv_result r = mv_font_create(f.ctx, &fd, &generic);
    MV_CHECK(r == MV_OK || !required);
    mv_font_destroy(generic);
}

} // namespace

// A skin-tone modifier the chosen face lacks folds into its base instead
// of drawing .notdef (the empty box seen after a monochrome thumbs-up when
// no color emoji font is usable). The test fonts have no emoji modifiers;
// a modifier after "A" is in the same grapheme (it extends any base), so it
// takes the same path as one after an emoji in a monochrome emoji font.
void test_emoji_modifier_without_color_font(Fixture &f) {
    const std::string plain = "AB";
    const std::string tone = "A\xF0\x9F\x8F\xBD" "B"; // A U+1F3FD B
    const std::string tones = "A\xF0\x9F\x8F\xBB\xF0\x9F\x8F\xBF" "B"; // two modifiers
    mv_text_layout *lp = f.layout(plain);
    mv_text_layout *lt = f.layout(tone);
    mv_text_layout *ls = f.layout(tones);
    const float wp = metrics(lp).width;
    MV_CHECK(wp > 0.0f);
    // No box: the modifier adds no width.
    MV_CHECK(std::fabs(metrics(lt).width - wp) < 0.01f);
    MV_CHECK(std::fabs(metrics(ls).width - wp) < 0.01f);
    // Still one grapheme: the caret skips the modifier with its base.
    MV_CHECK_EQ(move(lt, 0, MV_CARET_NEXT_CHAR), 5U);
    MV_CHECK_EQ(move(lt, 5, MV_CARET_PREV_CHAR), 0U);
    MV_CHECK(std::fabs(caret(lt, 5).x - caret(lp, 1).x) < 0.01f);
    check_caret_round_trip(lt, tone);
    // Selecting the base selects the whole sequence, at the base's width.
    const auto rects = selection(lt, 0, 5);
    MV_CHECK_EQ(rects.size(), 1U);
    if (rects.size() == 1U) {
        MV_CHECK(std::fabs(rects[0].width - caret(lp, 1).x) < 0.01f);
    }
    mv_text_layout_destroy(ls);
    mv_text_layout_destroy(lt);
    mv_text_layout_destroy(lp);
}

// Bitmap color emoji (CBDT PNG strike, like Noto Color Emoji): drawn in
// color, scaled from the font's one 109 ppem strike to the requested size,
// the skin-tone sequence as one glyph, and spaces next to an emoji keep the
// text font's width.
struct QuadLog {
    struct Quad {
        uint32_t format;
        mv_image_quad q;
        bool colorful; // some pixel with clearly different R, G, B
    };
    std::vector<Quad> quads;
};

void log_quads(const mv_image_view *image, const mv_image_quad *quads, size_t count, void *userdata) {
    auto &log = *static_cast<QuadLog *>(userdata);
    for (size_t i = 0; i < count; ++i) {
        bool colorful = false;
        if (image->format == MV_PIXEL_RGBA8_PREMUL) {
            for (int32_t y = 0; y < quads[i].height && !colorful; ++y) {
                const uint8_t *row = image->pixels + static_cast<size_t>(quads[i].src_y + y) *
                                                         static_cast<size_t>(image->stride);
                for (int32_t x = 0; x < quads[i].width; ++x) {
                    const uint8_t *px = row + static_cast<size_t>(quads[i].src_x + x) * 4U;
                    if (px[3] > 200 && std::abs(int(px[0]) - int(px[2])) > 60) {
                        colorful = true;
                        break;
                    }
                }
            }
        }
        log.quads.push_back({image->format, quads[i], colorful});
    }
}

void test_color_bitmap_emoji(Fixture &f) {
#if defined(MIYOV_TEST_PNG_GLYPHS)
    const std::string path = std::string(MIYOV_TEST_FONT_DIR) + "/MiyovTestEmoji.ttf";
    MV_CHECK_EQ(mv_font_register_file(f.ctx, "Miyov Emoji", path.c_str()), MV_OK);
    mv_font *font = f.make_font("Miyov Sans, Miyov Emoji", 32.0f);
    auto draw = [&](const std::string &t, float scale) {
        QuadLog log;
        mv_text_layout *l = f.layout(t, 0.0f, MV_TEXT_DIRECTION_AUTO, MV_TEXT_ALIGN_START, font);
        MV_CHECK_EQ(mv_text_layout_draw(l, mv_point{0.0f, 0.0f}, scale, nullptr, log_quads, &log), MV_OK);
        mv_text_layout_destroy(l);
        return log;
    };
    auto color_quads = [](const QuadLog &log) {
        std::vector<QuadLog::Quad> out;
        for (const auto &q : log.quads) {
            if (q.format == MV_PIXEL_RGBA8_PREMUL) {
                out.push_back(q);
            }
        }
        return out;
    };

    // U+1F600 grinning face between two letters.
    const QuadLog face = draw("A\xF0\x9F\x98\x80" "B", 1.0f);
    const auto faces = color_quads(face);
    MV_CHECK_EQ(faces.size(), 1U);
    if (faces.size() == 1U) {
        MV_CHECK(faces[0].colorful);
        // Scaled from 136 x 128 at 109 ppem to about 32 px, not drawn at
        // the strike's size.
        MV_CHECK(faces[0].q.width >= 30 && faces[0].q.width <= 46);
        MV_CHECK(faces[0].q.height >= 28 && faces[0].q.height <= 44);
    }
    MV_CHECK_EQ(face.quads.size(), 3U); // A, emoji, B
    // At 2x the bitmap doubles.
    const auto faces2 = color_quads(draw("\xF0\x9F\x98\x80", 2.0f));
    MV_CHECK_EQ(faces2.size(), 1U);
    if (faces.size() == 1U && faces2.size() == 1U) {
        MV_CHECK(std::abs(faces2[0].q.width - 2 * faces[0].q.width) <= 2);
    }

    // Thumbs up + medium skin tone: the font's ligature, one color glyph.
    const auto thumbs = color_quads(draw("\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD", 1.0f));
    MV_CHECK_EQ(thumbs.size(), 1U);
    if (thumbs.size() == 1U) {
        MV_CHECK(thumbs[0].colorful);
    }

    // A space between two emoji is the text font's space, not the emoji
    // font's much wider one.
    mv_text_layout *two = f.layout("\xF0\x9F\x98\x80 \xF0\x9F\x98\x80", 0.0f, MV_TEXT_DIRECTION_AUTO,
                                   MV_TEXT_ALIGN_START, font);
    mv_text_layout *one = f.layout("\xF0\x9F\x98\x80", 0.0f, MV_TEXT_DIRECTION_AUTO, MV_TEXT_ALIGN_START, font);
    // The space spans bytes 4..5; at 32 px a text space is about 8 px, the
    // emoji font's is as wide as an emoji.
    const float space = caret(two, 5).x - caret(two, 4).x;
    MV_CHECK(space > 4.0f && space < 14.0f);
    MV_CHECK(std::fabs(metrics(two).width - (2.0f * metrics(one).width + space)) < 0.5f);
    mv_text_layout_destroy(one);
    mv_text_layout_destroy(two);
    mv_font_destroy(font);
#else
    (void)f;
    std::printf("color bitmap emoji: skipped (built without MIYOV_WITH_PNG_GLYPHS)\n");
#endif
}

// The editor's selection, scripted: Shift+arrows and mouse drags across
// the Arabic and Hebrew lines of the text_editor sample. Whatever the
// motion, the highlight must cover exactly the graphemes of the logical
// selection (it may split into several boxes on mixed lines), and nothing
// else.
struct Box {
    float x0, x1, y0, y1;
};

std::vector<Box> boxes_of(const std::vector<mv_rect> &rects) {
    std::vector<Box> out;
    for (const mv_rect &r : rects) {
        out.push_back(Box{r.x, r.x + r.width, r.y, r.y + r.height});
    }
    return out;
}

bool inside(const std::vector<Box> &boxes, float x, float y) {
    for (const Box &b : boxes) {
        if (x > b.x0 && x < b.x1 && y > b.y0 && y < b.y1) {
            return true;
        }
    }
    return false;
}

// Checks the highlight of [a, b) against each grapheme's own box.
bool highlight_matches(const mv_text_layout *l, const std::string &t, size_t a, size_t b) {
    const size_t lo = std::min(a, b);
    const size_t hi = std::max(a, b);
    const std::vector<Box> sel = boxes_of(selection(l, lo, hi));
    const std::vector<size_t> g = graphemes(t);
    bool ok = true;
    for (size_t i = 0; i + 1 < g.size(); ++i) {
        if (t[g[i]] == '\n') {
            continue;
        }
        const std::vector<Box> own = boxes_of(selection(l, g[i], g[i + 1]));
        for (const Box &o : own) {
            if (o.x1 - o.x0 < 1.0f) {
                continue; // zero-width (marks, controls)
            }
            const float cx = (o.x0 + o.x1) * 0.5f;
            const float cy = (o.y0 + o.y1) * 0.5f;
            const bool selected = g[i] >= lo && g[i + 1] <= hi;
            if (inside(sel, cx, cy) != selected) {
                std::fprintf(stderr, "highlight [%zu,%zu): grapheme at %zu (x %.1f..%.1f) %s\n", lo, hi, g[i],
                             static_cast<double>(o.x0), static_cast<double>(o.x1),
                             selected ? "selected but not highlighted" : "highlighted but not selected");
                ok = false;
            }
        }
    }
    // Boxes never overlap (no double-drawn highlight).
    for (size_t i = 0; i < sel.size(); ++i) {
        for (size_t j = i + 1; j < sel.size(); ++j) {
            const float ox = std::min(sel[i].x1, sel[j].x1) - std::max(sel[i].x0, sel[j].x0);
            const float oy = std::min(sel[i].y1, sel[j].y1) - std::max(sel[i].y0, sel[j].y0);
            if (ox > 0.5f && oy > 0.5f) {
                std::fprintf(stderr, "highlight [%zu,%zu): boxes %zu and %zu overlap\n", lo, hi, i, j);
                ok = false;
            }
        }
    }
    return ok;
}

void test_bidi_selection_editing(Fixture &f) {
    const std::string doc =
        "Hello editor.\n"
        "\xD8\xA7\xD9\x84\xD8\xB9\xD8\xB1\xD8\xA8\xD9\x8A\xD8\xA9 \xD9\x85\xD9\x86 "
        "\xD8\xA7\xD9\x84\xD9\x8A\xD9\x85\xD9\x8A\xD9\x86 with English 2026 inside.\n"
        "\xD7\xA2\xD7\x91\xD7\xA8\xD7\x99\xD7\xAA \xD7\x95\xD7\x92\xD7\x9D MiyovUI.\n"
        "End.";
    mv_text_layout *l = f.layout(doc, 700.0f);
    const size_t arabic = doc.find('\n') + 1;
    const size_t hebrew = doc.find('\n', arabic) + 1;
    const size_t hebrew_end = doc.find('\n', hebrew);
    MV_CHECK_EQ(line_at(l, 1).direction, static_cast<uint32_t>(MV_TEXT_DIRECTION_RTL));
    MV_CHECK_EQ(line_at(l, 2).direction, static_cast<uint32_t>(MV_TEXT_DIRECTION_RTL));

    int bad = 0;
    // Shift+Left from the start of the Arabic line (its right edge): every
    // step moves the caret left on screen until the line's left end, and the
    // highlight is always the logical selection.
    {
        size_t caret_at = arabic;
        float x = caret(l, caret_at).x;
        int steps = 0;
        for (; steps < 80; ++steps) {
            const size_t next = move(l, caret_at, MV_CARET_VISUAL_LEFT);
            if (next == caret_at || caret(l, next).y > caret(l, arabic).y + 1.0f) {
                break;
            }
            caret_at = next;
            const float nx = caret(l, caret_at).x;
            if (!(nx < x + 0.01f)) {
                std::fprintf(stderr, "Shift+Left step %d: caret went right (%.1f -> %.1f)\n", steps,
                             static_cast<double>(x), static_cast<double>(nx));
                ++bad;
            }
            x = nx;
            bad += highlight_matches(l, doc, arabic, caret_at) ? 0 : 1;
        }
        MV_CHECK(steps > 20); // walked the whole line, through the English words
    }
    // Shift+Right from the end of the Hebrew line (its left edge) back to its start.
    {
        size_t caret_at = hebrew_end;
        for (int steps = 0; steps < 40; ++steps) {
            const size_t next = move(l, caret_at, MV_CARET_VISUAL_RIGHT);
            if (next == caret_at || next < hebrew || next > hebrew_end) {
                break;
            }
            caret_at = next;
            bad += highlight_matches(l, doc, hebrew_end, caret_at) ? 0 : 1;
        }
    }
    // Mouse drags: press at one point, move through others; the anchor is
    // the hit-tested press, the caret the hit-tested pointer.
    {
        const mv_rect ar_line = caret(l, arabic);
        const mv_rect he_line = caret(l, hebrew);
        const float ay = ar_line.y + ar_line.height * 0.5f;
        const float hy = he_line.y + he_line.height * 0.5f;
        // Points across the Arabic line's ink, right to left.
        const mv_text_line ar = line_at(l, 1);
        const float xs[] = {ar.x + ar.width - 2.0f, ar.x + ar.width * 0.8f, ar.x + ar.width * 0.6f,
                            ar.x + ar.width * 0.45f, ar.x + ar.width * 0.3f, ar.x + 2.0f};
        for (float px : xs) {
            const size_t anchor = hit(l, px, ay);
            for (float qx : xs) {
                bad += highlight_matches(l, doc, anchor, hit(l, qx, ay)) ? 0 : 1; // within the Arabic line
                bad += highlight_matches(l, doc, anchor, hit(l, qx, hy)) ? 0 : 1; // down into the Hebrew line
            }
            // The hit-tested caret lands where the pointer is (within one
            // grapheme of it).
            const mv_rect c = caret(l, anchor);
            if (!(std::fabs(c.x - px) < 24.0f)) {
                std::fprintf(stderr, "drag press at x %.1f put the caret at x %.1f\n", static_cast<double>(px),
                             static_cast<double>(c.x));
                ++bad;
            }
        }
    }
    MV_CHECK_EQ(bad, 0);
    mv_text_layout_destroy(l);
}

// mv_text_layout_get_line_clusters: one entry per grapheme in logical
// order, matching the selection box of that grapheme, for LTR, RTL and
// wrapped text; argument and capacity handling.
void test_line_clusters(Fixture &f) {
    for (const std::string &t : {std::string("Hello, w\xC3\xB6rld"), std::string("مرحبا بالعالم"),
                                 std::string("one two three four five six seven")}) {
        mv_text_layout *l = f.layout(t, 90.0f);
        const mv_text_metrics m = metrics(l);
        size_t total = 0;
        for (uint32_t li = 0; li < m.line_count; ++li) {
            const mv_text_line line = line_at(l, li);
            size_t n = 0;
            const mv_result probe = mv_text_layout_get_line_clusters(l, li, nullptr, 0, &n);
            MV_CHECK(probe == MV_ERROR_LIMIT_REACHED || (probe == MV_OK && n == 0));
            std::vector<mv_text_cluster> cs(n);
            size_t again = 0;
            MV_CHECK_EQ(mv_text_layout_get_line_clusters(l, li, cs.data(), cs.size(), &again), MV_OK);
            MV_CHECK_EQ(again, n);
            for (size_t i = 0; i < cs.size(); ++i) {
                MV_CHECK(cs[i].byte_start >= line.byte_start && cs[i].byte_end <= line.byte_end + 1);
                MV_CHECK(cs[i].byte_end > cs[i].byte_start && cs[i].width >= 0.0f);
                if (i > 0) {
                    MV_CHECK_EQ(cs[i].byte_start, cs[i - 1].byte_end); // logical order, no gaps
                }
                MV_CHECK_EQ(mv_utf8_next_grapheme(t.data(), t.size(), cs[i].byte_start), cs[i].byte_end);
                const auto r = selection(l, cs[i].byte_start, cs[i].byte_end);
                if (!r.empty() && cs[i].width > 0.0f) {
                    MV_CHECK(std::fabs(r[0].x - cs[i].x) < 0.01f);
                    MV_CHECK(std::fabs(r[0].width - cs[i].width) < 0.01f);
                }
            }
            if (n > 1) {
                mv_text_cluster one{};
                MV_CHECK_EQ(mv_text_layout_get_line_clusters(l, li, &one, 1, &again), MV_ERROR_LIMIT_REACHED);
                MV_CHECK_EQ(one.byte_start, cs[0].byte_start);
            }
            total += n;
        }
        MV_CHECK(total + 8 >= graphemes(t).size() - 1); // spaces at wraps may hang
        size_t n = 0;
        MV_CHECK_EQ(mv_text_layout_get_line_clusters(l, m.line_count, nullptr, 0, &n), MV_ERROR_NOT_FOUND);
        MV_CHECK_EQ(mv_text_layout_get_line_clusters(nullptr, 0, nullptr, 0, &n), MV_ERROR_INVALID_ARGUMENT);
        MV_CHECK_EQ(mv_text_layout_get_line_clusters(l, 0, nullptr, 0, nullptr), MV_ERROR_INVALID_ARGUMENT);
        MV_CHECK_EQ(mv_text_layout_get_line_clusters(l, 0, nullptr, 3, &n), MV_ERROR_INVALID_ARGUMENT);
        mv_text_layout_destroy(l);
    }
}

int main() {
    Fixture f;
    test_api_validation(f);
    test_latin_single_line(f);
    test_wrapping(f);
    test_rtl_and_bidi(f);
    test_cjk_and_complex(f);
    test_invalid_utf8(f);
    test_multiscript_document(f);
    test_atlas_and_trim(f);
    test_emoji_modifier_without_color_font(f);
    test_color_bitmap_emoji(f);
    test_bidi_selection_editing(f);
    test_line_clusters(f);
    test_system_fallback(f);
    MV_TEST_MAIN_END();
}
