// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Frame-time budget: a long multi-script document scrolled and edited the
// way an editor built on Layer 1 would do it, headless (no window):
//
//   document  2,000 paragraphs cycled from tests/data/multiscript.txt (Latin,
//             Cyrillic, Greek, Arabic, Hebrew, Devanagari, Chinese, Japanese,
//             Korean, mixed bidi), about 400 KB of UTF-8
//   shaping   miyov-text: one mv_text_layout per paragraph, created lazily
//             when it first scrolls into view, re-created when edited
//   layout    miyov-layout: toolbar, sidebar and a scroll view whose content
//             column has one measured node per paragraph, solved every
//             frame (incremental: only the changed paragraphs are measured)
//   painting  miyov-render software canvas, 1280x800 logical at the given
//             scale, whole frame repainted (worst case: no damage culling):
//             chrome, visible paragraphs, selection rects and caret
//
// Each frame is input -> shaping -> layout -> paint -> end_frame, timed on
// the wall clock. Phases: scroll down by small steps, page jumps, scroll
// back up, then type and delete multi-script text in the middle of the
// document with a live selection, keeping the caret in view.
//
// Budget: every frame after the first <= 16.7 ms (60 Hz); the first frame
// (cold glyph atlas, font fallback) <= 100 ms, part of the startup budget. Shared CI machines preempt
// processes at random, so the run is repeated (MIYOV_BENCH_RUNS, default 3)
// with identical, deterministic input and each frame's time is the minimum
// over runs: a frame that is really slow is slow in every run, a frame that
// was preempted once is not. The raw worst frame is reported as well.
// The gate applies only to optimized builds without sanitizers
// (MIYOV_BENCH_ENFORCE); other builds report the numbers.
//
// Options: --scale <s>  (default 1), MIYOV_BENCH_REPORT=<file> appends a
// Markdown table row for the CI job summary.

#include "mv_test.hpp"

#include <miyov/layout.h>
#include <miyov/render.h>
#include <miyov/text.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#ifndef MIYOV_TEST_FONT_DIR
#error "MIYOV_TEST_FONT_DIR must point at tests/fonts"
#endif

namespace {

using Clock = std::chrono::steady_clock;

constexpr int kParagraphs = 2000;
constexpr float kWidth = 1280.0f;
constexpr float kHeight = 800.0f;
constexpr float kToolbar = 40.0f;
constexpr float kSidebar = 220.0f;
constexpr float kPadding = 24.0f;
constexpr float kParagraphGap = 10.0f;
constexpr float kEstimatedHeight = 90.0f; // before a paragraph is shaped
constexpr double kBudgetMs = 1000.0 / 60.0;
// The first frame rasterizes every glyph on screen into a cold atlas and
// resolves system font fallback: it counts toward startup time (roadmap:
// < 100 ms to the first painted window), not the per-frame budget.
constexpr double kFirstFrameBudgetMs = 100.0;

const char *kChain = "Miyov Sans, Miyov Arabic, Miyov Hebrew, Miyov Devanagari, Miyov CJK";

struct Paragraph {
    std::string text;
    mv_text_layout *layout = nullptr;
    mv_layout_node *node = nullptr; // owned by the layout tree
    float height = kEstimatedHeight;
};

struct FrameTimes {
    double shape = 0.0;
    double layout = 0.0;
    double paint = 0.0;
    double total = 0.0;
};

double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

mv_size measure_paragraph(mv_layout_node *, mv_size available, void *userdata) {
    const auto *p = static_cast<const Paragraph *>(userdata);
    return mv_size{std::isfinite(available.width) ? available.width : kWidth, p->height};
}

class Document {
  public:
    Document(const std::vector<std::string> &lines, float scale) : scale_(scale) {
        MV_CHECK_EQ(mv_text_context_create(&ctx_), MV_OK);
        const char *files[][2] = {{"Miyov Sans", "MiyovTestSans.ttf"},
                                  {"Miyov Arabic", "MiyovTestArabic.ttf"},
                                  {"Miyov Hebrew", "MiyovTestHebrew.ttf"},
                                  {"Miyov Devanagari", "MiyovTestDevanagari.ttf"},
                                  {"Miyov CJK", "MiyovTestCJK.otf"}};
        for (const auto &f : files) {
            const std::string path = std::string(MIYOV_TEST_FONT_DIR) + "/" + f[1];
            MV_CHECK_EQ(mv_font_register_file(ctx_, f[0], path.c_str()), MV_OK);
        }
        mv_font_desc fd{};
        fd.struct_size = sizeof(fd);
        fd.family = kChain;
        fd.size = 16.0f;
        MV_CHECK_EQ(mv_font_create(ctx_, &fd, &font_), MV_OK);

        mv_surface_desc surface{};
        surface.struct_size = sizeof(surface);
        mv_canvas_desc cd{};
        cd.struct_size = sizeof(cd);
        cd.surface = &surface;
        cd.backend = MV_RENDER_BACKEND_SOFTWARE;
        surface.kind = MV_SURFACE_HEADLESS;
        surface.pixel_width = static_cast<int32_t>(std::lround(kWidth * scale));
        surface.pixel_height = static_cast<int32_t>(std::lround(kHeight * scale));
        surface.dpi_scale = scale;
        MV_CHECK_EQ(mv_canvas_create(&cd, &canvas_), MV_OK);

        // root (column): toolbar, body (row): sidebar, editor (column of paragraphs)
        mv_layout_style s;
        mv_layout_style_init(&s, sizeof(s));
        MV_CHECK_EQ(mv_layout_node_create(&root_), MV_OK);
        s.direction = MV_FLEX_COLUMN;
        s.width = mv_dimension{kWidth, MV_UNIT_POINTS};
        s.height = mv_dimension{kHeight, MV_UNIT_POINTS};
        mv_layout_node_set_style(root_, &s);

        mv_layout_node *toolbar = nullptr;
        mv_layout_node_create(&toolbar);
        mv_layout_style_init(&s, sizeof(s));
        s.height = mv_dimension{kToolbar, MV_UNIT_POINTS};
        mv_layout_node_set_style(toolbar, &s);
        mv_layout_node_append_child(root_, toolbar);

        mv_layout_node *body = nullptr;
        mv_layout_node_create(&body);
        mv_layout_style_init(&s, sizeof(s));
        s.direction = MV_FLEX_ROW;
        s.flex_grow = 1.0f;
        s.flex_basis = mv_dimension{0.0f, MV_UNIT_POINTS};
        s.min_height = mv_dimension{0.0f, MV_UNIT_POINTS};
        mv_layout_node_set_style(body, &s);
        mv_layout_node_append_child(root_, body);

        mv_layout_node *sidebar = nullptr;
        mv_layout_node_create(&sidebar);
        mv_layout_style_init(&s, sizeof(s));
        s.width = mv_dimension{kSidebar, MV_UNIT_POINTS};
        mv_layout_node_set_style(sidebar, &s);
        mv_layout_node_append_child(body, sidebar);

        // Scroll view: fills the rest of the body (min size 0, like an
        // overflow container) and holds one auto-height content column.
        mv_layout_node *view = nullptr;
        mv_layout_node_create(&view);
        mv_layout_style_init(&s, sizeof(s));
        s.direction = MV_FLEX_COLUMN;
        s.flex_grow = 1.0f;
        s.flex_shrink = 1.0f;
        s.flex_basis = mv_dimension{0.0f, MV_UNIT_POINTS};
        s.min_width = mv_dimension{0.0f, MV_UNIT_POINTS};
        s.min_height = mv_dimension{0.0f, MV_UNIT_POINTS};
        mv_layout_node_set_style(view, &s);
        mv_layout_node_append_child(body, view);

        mv_layout_node_create(&editor_);
        mv_layout_style_init(&s, sizeof(s));
        s.direction = MV_FLEX_COLUMN;
        s.flex_shrink = 0.0f;
        s.row_gap = kParagraphGap;
        s.padding = mv_edges{kPadding, kPadding, kPadding, kPadding};
        mv_layout_node_set_style(editor_, &s);
        mv_layout_node_append_child(view, editor_);

        paragraphs_.resize(kParagraphs);
        for (int i = 0; i < kParagraphs; ++i) {
            Paragraph &p = paragraphs_[static_cast<size_t>(i)];
            p.text = lines[static_cast<size_t>(i) % lines.size()];
            if (i % 7 == 3) { // some longer paragraphs: two source lines joined
                p.text += " " + lines[static_cast<size_t>(i + 3) % lines.size()];
            }
            mv_layout_node_create(&p.node);
            mv_layout_style_init(&s, sizeof(s));
            s.flex_shrink = 0.0f;
            mv_layout_node_set_style(p.node, &s);
            mv_layout_node_set_measure(p.node, measure_paragraph, &p);
            mv_layout_node_append_child(editor_, p.node);
        }
        text_width_ = kWidth - kSidebar - 2.0f * kPadding;
    }

    ~Document() {
        for (Paragraph &p : paragraphs_) {
            mv_text_layout_destroy(p.layout);
        }
        mv_layout_node_destroy(root_);
        mv_canvas_destroy(canvas_);
        mv_font_destroy(font_);
        mv_text_context_destroy(ctx_);
    }
    Document(const Document &) = delete;
    Document &operator=(const Document &) = delete;

    size_t bytes() const {
        size_t n = 0;
        for (const Paragraph &p : paragraphs_) {
            n += p.text.size() + 1;
        }
        return n;
    }

    // One frame. `scroll_delta` scrolls; `edit` (if not null) runs first.
    template <typename Edit> FrameTimes frame(float scroll_delta, Edit &&edit) {
        FrameTimes t;
        const auto start = Clock::now();
        // Input + shaping of what changed.
        auto mark = Clock::now();
        edit(*this);
        scroll_ = std::clamp(scroll_ + scroll_delta, 0.0f, std::max(0.0f, content_height_ - viewport_height()));
        t.shape += ms_since(mark);

        // Layout, then shape whatever became visible and solve again
        // (estimated heights are replaced by real ones).
        for (int pass = 0; pass < 3; ++pass) {
            mark = Clock::now();
            MV_CHECK_EQ(mv_layout_compute(root_, mv_size{kWidth, kHeight}), MV_OK);
            mv_rect frame{};
            mv_layout_node_get_frame(editor_, &frame);
            editor_frame_ = frame;
            content_height_ = frame.height;
            find_visible();
            t.layout += ms_since(mark);
            mark = Clock::now();
            const bool shaped = shape_visible();
            t.shape += ms_since(mark);
            if (!shaped) {
                break;
            }
        }

        mark = Clock::now();
        paint();
        t.paint = ms_since(mark);
        t.total = ms_since(start);
        return t;
    }

    // Editing helpers (called inside a frame).
    void place_caret(size_t index, size_t offset) {
        edit_ = index;
        caret_ = std::min(offset, paragraphs_[index].text.size());
        anchor_ = caret_;
    }
    void insert(const char *utf8) {
        Paragraph &p = paragraphs_[edit_];
        p.text.insert(caret_, utf8);
        caret_ += std::strlen(utf8);
        reshape(p);
        scroll_to_caret();
    }
    void backspace() {
        Paragraph &p = paragraphs_[edit_];
        const size_t prev = mv_utf8_prev_grapheme(p.text.data(), p.text.size(), caret_);
        p.text.erase(prev, caret_ - prev);
        caret_ = prev;
        anchor_ = std::min(anchor_, caret_);
        reshape(p);
        scroll_to_caret();
    }
    void move(uint32_t motion, bool extend) {
        const Paragraph &p = paragraphs_[edit_];
        if (p.layout != nullptr) {
            size_t out = caret_;
            mv_text_layout_move_caret(p.layout, caret_, motion, &out);
            caret_ = out;
        }
        if (!extend) {
            anchor_ = caret_;
        }
        scroll_to_caret();
    }

  private:
    float viewport_height() const { return kHeight - kToolbar; }

    void reshape(Paragraph &p) {
        mv_text_layout_destroy(p.layout);
        p.layout = nullptr;
        mv_text_layout_desc d{};
        d.struct_size = sizeof(d);
        d.utf8 = p.text.data();
        d.utf8_length = p.text.size();
        d.font = font_;
        d.max_width = text_width_;
        MV_CHECK_EQ(mv_text_layout_create(ctx_, &d, &p.layout), MV_OK);
        mv_text_metrics m{};
        mv_text_layout_get_metrics(p.layout, &m);
        if (m.height != p.height) {
            p.height = m.height;
            mv_layout_node_mark_dirty(p.node);
        }
    }

    void find_visible() {
        // Paragraph frames are in editor space and increase with the index.
        auto top_of = [&](size_t i) {
            mv_rect f{};
            mv_layout_node_get_frame(paragraphs_[i].node, &f);
            return f;
        };
        const float view_top = scroll_;
        const float view_bottom = scroll_ + viewport_height();
        size_t lo = 0;
        size_t hi = paragraphs_.size();
        while (lo < hi) { // first paragraph whose bottom is below the view top
            const size_t mid = (lo + hi) / 2;
            const mv_rect f = top_of(mid);
            if (f.y + f.height < view_top) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        first_ = lo;
        last_ = lo;
        while (last_ < paragraphs_.size() && top_of(last_).y < view_bottom) {
            ++last_;
        }
    }

    bool shape_visible() {
        bool any = false;
        for (size_t i = first_; i < last_; ++i) {
            if (paragraphs_[i].layout == nullptr) {
                reshape(paragraphs_[i]);
                any = true;
            }
        }
        return any;
    }

    void scroll_to_caret() {
        const Paragraph &p = paragraphs_[edit_];
        if (p.layout == nullptr) {
            return;
        }
        mv_rect caret{};
        mv_text_layout_caret_rect(p.layout, caret_, &caret);
        mv_rect f{};
        mv_layout_node_get_frame(p.node, &f);
        const float y = f.y + caret.y;
        if (y < scroll_) {
            scroll_ = y;
        } else if (y + caret.height > scroll_ + viewport_height()) {
            scroll_ = y + caret.height - viewport_height();
        }
    }

    static void draw_glyphs(const mv_image_view *atlas, const mv_image_quad *quads, size_t count, void *userdata) {
        auto *self = static_cast<Document *>(userdata);
        if (mv_canvas_draw_image_quads(self->canvas_, atlas, quads, count, mv_color{0.1f, 0.1f, 0.12f, 1.0f}) !=
            MV_OK) {
            self->draw_errors_++;
        }
    }

    void paint() {
        MV_CHECK_EQ(mv_canvas_begin_frame(canvas_, nullptr), MV_OK);
        mv_canvas_clear(canvas_, mv_color{1.0f, 1.0f, 1.0f, 1.0f});
        const mv_rect toolbar{0.0f, 0.0f, kWidth, kToolbar};
        mv_canvas_fill_rect(canvas_, &toolbar, mv_color{0.93f, 0.93f, 0.95f, 1.0f});
        const mv_rect sidebar{0.0f, kToolbar, kSidebar, kHeight - kToolbar};
        mv_canvas_fill_rect(canvas_, &sidebar, mv_color{0.96f, 0.96f, 0.97f, 1.0f});

        const float ex = kSidebar;
        const float ey = kToolbar;
        const mv_rect view{ex, ey, kWidth - ex, kHeight - ey};
        mv_canvas_push_clip(canvas_, &view);
        for (size_t i = first_; i < last_; ++i) {
            const Paragraph &p = paragraphs_[i];
            if (p.layout == nullptr) {
                continue;
            }
            mv_rect f{};
            mv_layout_node_get_frame(p.node, &f);
            const mv_point origin{ex + f.x, ey + f.y - scroll_};
            if (i == edit_ && caret_ != anchor_) {
                mv_rect rects[64];
                size_t n = 0;
                mv_text_layout_selection_rects(p.layout, anchor_, caret_, rects, 64, &n);
                for (size_t k = 0; k < std::min<size_t>(n, 64); ++k) {
                    mv_rect r = rects[k];
                    r.x += origin.x;
                    r.y += origin.y;
                    mv_canvas_fill_rect(canvas_, &r, mv_color{0.6f, 0.75f, 1.0f, 1.0f});
                }
            }
            mv_text_layout_draw(p.layout, origin, scale_, &view, draw_glyphs, this);
            if (i == edit_) {
                mv_rect c{};
                mv_text_layout_caret_rect(p.layout, caret_, &c);
                c.x += origin.x;
                c.y += origin.y;
                c.width = 1.5f;
                mv_canvas_fill_rect(canvas_, &c, mv_color{0.0f, 0.0f, 0.0f, 1.0f});
            }
        }
        mv_canvas_pop_clip(canvas_);
        MV_CHECK_EQ(mv_canvas_end_frame(canvas_), MV_OK);
    }

  public:
    int draw_errors_ = 0;
    size_t first_ = 0;
    size_t last_ = 0;

  private:
    float scale_;
    mv_text_context *ctx_ = nullptr;
    mv_font *font_ = nullptr;
    mv_canvas *canvas_ = nullptr;
    mv_layout_node *root_ = nullptr;
    mv_layout_node *editor_ = nullptr;
    mv_rect editor_frame_{};
    std::vector<Paragraph> paragraphs_;
    float text_width_ = 0.0f;
    float scroll_ = 0.0f;
    float content_height_ = 0.0f;
    size_t edit_ = 0;
    size_t caret_ = 0;
    size_t anchor_ = 0;
};

struct Phase {
    const char *name;
    size_t begin;
    size_t end;
};

// The deterministic script; returns per-frame times and the phase table.
// `divisor` shortens every phase for builds whose numbers are informational
// (debug and sanitizer builds), so they still walk every code path quickly.
std::vector<FrameTimes> run_once(const std::vector<std::string> &lines, float scale, int divisor,
                                 std::vector<Phase> &phases, size_t &doc_bytes, int &draw_errors) {
    auto count = [divisor](int full) { return std::max(1, full / divisor); };
    Document doc(lines, scale);
    doc_bytes = doc.bytes();
    std::vector<FrameTimes> frames;
    auto none = [](Document &) {};
    phases.clear();

    phases.push_back({"first frame", frames.size(), 0});
    frames.push_back(doc.frame(0.0f, none));
    phases.back().end = frames.size();

    phases.push_back({"scroll (60 px/frame)", frames.size(), 0});
    for (int i = 0; i < count(600); ++i) {
        frames.push_back(doc.frame(60.0f, none));
    }
    phases.back().end = frames.size();

    phases.push_back({"page down (760 px/frame)", frames.size(), 0});
    for (int i = 0; i < count(150); ++i) {
        frames.push_back(doc.frame(760.0f, none));
    }
    phases.back().end = frames.size();

    phases.push_back({"fling up (2400 px/frame)", frames.size(), 0});
    for (int i = 0; i < count(60); ++i) {
        frames.push_back(doc.frame(-2400.0f, none));
    }
    phases.back().end = frames.size();

    // Type into a mixed-script paragraph in the middle of the document.
    phases.push_back({"edit (type, delete, select)", frames.size(), 0});
    const size_t target = kParagraphs / 2 + 9; // the "Mixed:" line
    frames.push_back(doc.frame(0.0f, [&](Document &d) {
        d.place_caret(target, 40);
        d.insert(" ");
    }));
    const char *typed[] = {"a", "b", "\xD1\x8F", "\xCE\xB1", "\xD8\xB9", "\xD7\xA9", "\xE0\xA4\x95",
                           "\xE4\xBD\xA0", "\xE3\x81\x82", "\xED\x95\x9C", " ", "1", "\xE2\x80\x94"};
    for (int i = 0; i < std::max(40, count(600)); ++i) {
        frames.push_back(doc.frame(0.0f, [&](Document &d) {
            const int step = i % 20;
            if (step < 13) {
                d.insert(typed[step]);
            } else if (step < 16) {
                d.backspace();
            } else if (step < 18) {
                d.move(MV_CARET_PREV_WORD, true); // grow a selection
            } else {
                d.move(i % 40 < 20 ? MV_CARET_LINE_DOWN : MV_CARET_LINE_UP, false);
            }
        }));
    }
    phases.back().end = frames.size();
    draw_errors = doc.draw_errors_;
    return frames;
}

double percentile(std::vector<double> v, double p) {
    if (v.empty()) {
        return 0.0;
    }
    std::sort(v.begin(), v.end());
    const size_t i = std::min(v.size() - 1, static_cast<size_t>(std::ceil(p * static_cast<double>(v.size()))) - 1);
    return v[i];
}

} // namespace

int main(int argc, char **argv) {
    float scale = 1.0f;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--scale") == 0) {
            scale = static_cast<float>(std::atof(argv[i + 1]));
        }
    }
#if defined(MIYOV_BENCH_ENFORCE)
    int runs = 3;
    int divisor = 1;
#else
    int runs = 1;    // numbers are informational only (debug or sanitizer build)
    int divisor = 5; // a shorter script keeps ASan/debug runs within the test timeout
#endif
    if (mv_test::test_env("MIYOV_BENCH_FULL") == "1") {
        divisor = 1;
    }
    const std::string runs_env = mv_test::test_env("MIYOV_BENCH_RUNS");
    if (!runs_env.empty()) {
        runs = std::max(1, std::atoi(runs_env.c_str()));
    }

    std::ifstream in(std::string(MIYOV_TEST_DATA_DIR) + "/multiscript.txt", std::ios::binary);
    std::vector<std::string> lines;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (!line.empty()) {
            lines.push_back(line);
        }
    }
    MV_CHECK(lines.size() >= 10);

    std::vector<Phase> phases;
    std::vector<FrameTimes> best;
    double raw_worst = 0.0;
    size_t doc_bytes = 0;
    int draw_errors = 0;
    for (int r = 0; r < runs; ++r) {
        std::vector<FrameTimes> frames = run_once(lines, scale, divisor, phases, doc_bytes, draw_errors);
        for (const FrameTimes &f : frames) {
            raw_worst = std::max(raw_worst, f.total);
        }
        if (best.empty()) {
            best = frames;
        } else {
            for (size_t i = 0; i < frames.size() && i < best.size(); ++i) {
                if (frames[i].total < best[i].total) {
                    best[i] = frames[i];
                }
            }
        }
    }
    MV_CHECK_EQ(draw_errors, 0);

    std::printf("long document: %d paragraphs, %zu KB UTF-8, %.0fx%.0f logical at scale %.2f, %d run(s)%s\n",
                kParagraphs, doc_bytes / 1024, static_cast<double>(kWidth), static_cast<double>(kHeight),
                static_cast<double>(scale), runs, divisor > 1 ? ", shortened script (informational build)" : "");
    std::printf("%-30s %7s %8s %8s %8s | %8s %8s %8s (max ms)\n", "phase", "frames", "p50", "p95", "max", "shape",
                "layout", "paint");
    double worst = 0.0;
    size_t worst_frame = 0;
    for (const Phase &ph : phases) {
        std::vector<double> total;
        double shape = 0.0;
        double layout = 0.0;
        double paint = 0.0;
        for (size_t i = ph.begin; i < ph.end; ++i) {
            total.push_back(best[i].total);
            shape = std::max(shape, best[i].shape);
            layout = std::max(layout, best[i].layout);
            paint = std::max(paint, best[i].paint);
            if (i > 0 && best[i].total > worst) { // frame 0 has its own budget
                worst = best[i].total;
                worst_frame = i;
            }
        }
        std::printf("%-30s %7zu %8.2f %8.2f %8.2f | %8.2f %8.2f %8.2f\n", ph.name, ph.end - ph.begin,
                    percentile(total, 0.5), percentile(total, 0.95), percentile(total, 1.0), shape, layout, paint);
    }
    std::printf("worst frame %.2f ms (frame %zu; raw worst over all runs %.2f ms), budget %.1f ms\n", worst,
                worst_frame, raw_worst, kBudgetMs);
    std::printf("first frame %.2f ms (cold glyph atlas and font fallback), budget %.0f ms\n", best[0].total,
                kFirstFrameBudgetMs);

    const std::string report = mv_test::test_env("MIYOV_BENCH_REPORT");
    if (!report.empty()) {
        std::ofstream out(report, std::ios::app);
        std::vector<double> all;
        for (const FrameTimes &f : best) {
            all.push_back(f.total);
        }
        char row[256];
        std::snprintf(row, sizeof(row),
                      "| long document x%.1f | %zu | %.2f ms | %.2f ms | %.2f ms | %.2f ms | %.1f ms (first %.0f ms) |\n",
                      static_cast<double>(scale), best.size(), percentile(all, 0.5), percentile(all, 0.95), worst,
                      best[0].total, kBudgetMs, kFirstFrameBudgetMs);
        out << row;
    }

#if defined(MIYOV_BENCH_ENFORCE)
    MV_CHECK(worst <= kBudgetMs);
    MV_CHECK(best[0].total <= kFirstFrameBudgetMs);
    if (worst > kBudgetMs) {
        std::printf("FAIL  frame %zu took %.2f ms, over the %.1f ms budget\n", worst_frame, worst, kBudgetMs);
    }
#else
    std::printf("NOTE  budget not enforced in this build (debug or sanitizers)\n");
#endif
    MV_TEST_MAIN_END();
}
