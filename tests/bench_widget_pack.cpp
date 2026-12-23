// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Phase 4 performance budgets for the core widget pack, measured headless
// on the software renderer like bench_framework: one window holding all 12
// pack widgets (a menu bar with four menus, a splitter, a 2,000-node tree,
// a tab view, a progress bar, tooltips, a number input, a text area with
// 20 KB of text, an image, a 100,000-row table, a date picker and a color
// picker), each used with the keyboard in its own phase. For every widget:
//
//   frames    worst frame < 16.7 ms
//   latency   input event handed to the window -> frame presented, for
//             input that changes what is drawn: worst <= 16.7 ms
//
// The first frame (fonts and shaping) is reported, not judged. It includes
// loading the fallback fonts for every script the documents use (a label on
// the first page shows them): finding and opening a CJK font is a one-time
// cost of 15-25 ms on Windows that would otherwise land on whichever
// widget first shows a CJK character, and is not that widget's frame time. Budgets are
// enforced with MIYOV_BENCH_ENFORCE (optimized builds without sanitizers)
// unless MIYOV_BENCH_REPORT_ONLY is set. MIYOV_SCALE sets the display scale
// (headless backend); MIYOV_BENCH_VERBOSE lists frames over 4 ms.
//
// Frames the OS took the thread away from (a VM pause, another program: CPU
// time under three quarters of the budget, thread off the CPU; see
// bench_thread_use.hpp) are listed and left out of the budgets; more than
// mv_bench::kMaxStalls of them still fails.
//
// No measured frame may open a font file (always checked, every build): the
// faces this window draws with, semibold included, are found by the first
// frame. A family lookup opens a new font file: 0.2-2 ms when the file is
// cached, 9.8 ms the first time on a fresh Windows runner (a 19 ms frame),
// and the likely cause of the 34-66 ms TabView frames seen on Windows, which
// paid for the Data tab's semibold table header. MIYOV_FONT_TRACE=1 prints
// every lookup with its time.
//
// No measured frame may read a font file from disk (Linux, with
// MIYOV_BENCH_COLD_FONTS). Opening a font only maps its file; the outlines are
// read by the first frame drawing a glyph from it. With a cold disk cache that
// was a 97 ms TabView frame on Windows CI, the Data tab's semibold header
// reading SEGUISB.TTF, and is now done after the first frame (mv_font_prefetch).
// bench_widget_pack.cold_fonts drops every font file from the page cache
// first (tests/tools/cold_fonts.sh), lets the read-ahead after the first frame
// land, then counts, around each measured frame, the resident pages of the
// font files the process has mapped (mincore).

#include "bench_thread_use.hpp"
#include "mv_test.hpp"

#include <miyov/miyov.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <sys/mman.h>
#endif

namespace {

using Clock = std::chrono::steady_clock;

constexpr double kFrameBudgetMs = 16.7;
constexpr double kLatencyBudgetMs = 16.7;
constexpr size_t kRows = 100000;

// A function, not a constant: MSVC /W4 rejects "if (constant && ...)".
bool enforced() {
#if defined(MIYOV_BENCH_ENFORCE)
    return mv_test::test_env("MIYOV_BENCH_REPORT_ONLY").empty();
#else
    return false;
#endif
}

uint64_t now_ns() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count());
}

struct Series {
    std::vector<double> ms;
    void add(double v) { ms.push_back(v); }
    double worst() const { return ms.empty() ? 0.0 : *std::max_element(ms.begin(), ms.end()); }
    double pct(double p) const {
        if (ms.empty()) {
            return 0.0;
        }
        std::vector<double> s = ms;
        std::sort(s.begin(), s.end());
        const auto i = static_cast<size_t>(p * static_cast<double>(s.size() - 1) + 0.5);
        return s[std::min(i, s.size() - 1)];
    }
};

struct Phase {
    const char *widget;
    Series frames;
    Series latency;
    double seconds = 0.0;
};

mv_widget *add(mv_widget *parent, uint32_t kind, const char *text = nullptr) {
    mv_widget *w = nullptr;
    MV_CHECK_EQ(mv_widget_create(parent, kind, &w), MV_OK);
    if (w != nullptr && text != nullptr) {
        mv_widget_set_text(w, text);
    }
    return w;
}

void grow(mv_widget *w) {
    mv_layout_style st{};
    st.struct_size = sizeof(st);
    mv_widget_get_layout_style(w, &st);
    st.flex_grow = 1.0f;
    st.flex_shrink = 1.0f;
    st.align_self = MV_ALIGN_STRETCH;
    mv_widget_set_layout_style(w, &st);
}

size_t cell_text(size_t row, size_t column, char *buffer, size_t size, void *) {
    static const char *const types[] = {"C++ source", "Header", "Markdown", "\xE6\x96\x87\xE4\xBB\xB6",
                                        "\xD0\xA4\xD0\xB0\xD0\xB9\xD0\xBB"};
    int n = 0;
    switch (column) {
    case 0:
        n = std::snprintf(buffer, size, "file_%06zu.txt", row + 1);
        break;
    case 1:
        n = std::snprintf(buffer, size, "%zu KB", (row * 37U) % 9000U + 1U);
        break;
    case 2:
        n = std::snprintf(buffer, size, "2026-%02zu-%02zu", row % 12U + 1U, row % 28U + 1U);
        break;
    default:
        n = std::snprintf(buffer, size, "%s", types[row % 5]);
        break;
    }
    return n < 0 ? 0U : static_cast<size_t>(n);
}

std::string notes_text() {
    std::string out;
    int line = 0;
    while (out.size() < 20000) {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "Line %d: the quick brown fox jumps over the lazy dog \xE2\x80\x94 "
                      "\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 \xE4\xBD\xA0\xE5\xA5\xBD\n",
                      ++line);
        out += buf;
    }
    return out;
}

class Bench {
  public:
    mv_app *app = nullptr;
    mv_ui_window *win = nullptr;
    mv_widget *bar = nullptr;
    mv_widget *split = nullptr;
    mv_widget *tree = nullptr;
    mv_widget *tabs = nullptr;
    mv_widget *progress = nullptr;
    mv_widget *button = nullptr;
    mv_widget *spin = nullptr;
    mv_widget *date = nullptr;
    mv_widget *color = nullptr;
    mv_widget *image = nullptr;
    mv_widget *area = nullptr;
    mv_widget *table = nullptr;
    double first_frame_ms = 0.0;
    std::vector<Phase> phases;
    size_t frames_opening_fonts = 0;
    size_t frames_reading_fonts = 0;
    size_t stalls = 0; // frames the OS took the thread away from (bench_thread_use.hpp)
    bool cold_fonts_ = !mv_test::test_env("MIYOV_BENCH_COLD_FONTS").empty();

    Bench() = default;
    ~Bench() { mv_app_destroy(app); }
    Bench(const Bench &) = delete;
    Bench &operator=(const Bench &) = delete;

    void build() {
        mv_app_desc ad{};
        ad.struct_size = sizeof(ad);
        ad.name = "bench_widget_pack";
        ad.chrome = MV_CHROME_WIN11;
        MV_CHECK_EQ(mv_app_create(&ad, &app), MV_OK);
        mv_ui_window_desc wd{};
        wd.struct_size = sizeof(wd);
        wd.title = "bench";
        wd.width = 1280;
        wd.height = 900;
        wd.chrome = MV_CHROME_APP_DEFAULT;
        MV_CHECK_EQ(mv_ui_window_create(app, &wd, &win), MV_OK);
        mv_widget *root = mv_ui_window_root(win);

        bar = add(root, MV_WIDGET_MENU_BAR, "Menu");
        const char *titles[] = {"&File", "&Edit", "&View", "&Help"};
        for (int m = 0; m < 4; ++m) {
            mv_widget *menu = nullptr;
            MV_CHECK_EQ(mv_menu_bar_add_menu(bar, titles[m], &menu), MV_OK);
            for (int i = 0; i < 8; ++i) {
                char item[32];
                std::snprintf(item, sizeof(item), "&Item %d", i + 1);
                mv_menu_add_item(menu, item, i < 4 ? static_cast<uint32_t>(MV_KEY_1) + static_cast<uint32_t>(i) : 0U,
                                 MV_MOD_CTRL | MV_MOD_SHIFT, i == 5 ? static_cast<uint32_t>(MV_MENU_ITEM_CHECKABLE) : 0U, nullptr);
                if (i == 3) {
                    mv_menu_add_separator(menu, nullptr);
                }
            }
        }

        split = add(root, MV_WIDGET_SPLITTER, "Panes");
        grow(split);
        mv_widget_set_value(split, 300.0);
        tree = add(split, MV_WIDGET_TREE_VIEW, "Project");
        grow(tree);
        for (int f = 0; f < 40; ++f) {
            char name[48];
            std::snprintf(name, sizeof(name), "Folder %d", f + 1);
            uint32_t folder = 0;
            mv_tree_view_add_node(tree, 0, name, &folder);
            for (int i = 0; i < 50; ++i) {
                std::snprintf(name, sizeof(name), "file_%02d_%02d.cpp", f + 1, i + 1);
                uint32_t id = 0;
                mv_tree_view_add_node(tree, folder, name, &id);
                if (i == 0) {
                    mv_tree_view_add_node(tree, id, "symbol", nullptr);
                }
            }
        }

        tabs = add(split, MV_WIDGET_TAB_VIEW, "Sections");
        grow(tabs);
        mv_widget *controls = nullptr;
        mv_tab_view_add_page(tabs, "Controls", &controls);
        // The scripts of the notes, so their fonts load with the first frame.
        add(controls, MV_WIDGET_LABEL,
            "Notes: the quick brown fox \xE2\x80\x94 \xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 "
            "\xE4\xBD\xA0\xE5\xA5\xBD");
        progress = add(controls, MV_WIDGET_PROGRESS_BAR, "Progress");
        mv_widget_set_size(progress, 300.0f, 0.0f);
        button = add(controls, MV_WIDGET_BUTTON, "Upload");
        mv_widget_set_tooltip(button, "Adds 1% to the progress bar");
        spin = add(controls, MV_WIDGET_SPIN_BOX, "Port");
        mv_widget_set_range(spin, 1.0, 65535.0, 1.0);
        mv_widget_set_value(spin, 8080.0);
        mv_widget_set_tooltip(spin, "TCP port");
        date = add(controls, MV_WIDGET_DATE_PICKER, "Due date");
        mv_date_picker_set_date(date, 2026, 12, 15);
        color = add(controls, MV_WIDGET_COLOR_PICKER, "Color");
        image = add(controls, MV_WIDGET_IMAGE, "Gradient");
        std::vector<uint8_t> px(512U * 512U * 4U);
        for (size_t i = 0; i < 512U * 512U; ++i) {
            px[i * 4U + 0U] = static_cast<uint8_t>(i % 512U / 2U);
            px[i * 4U + 1U] = static_cast<uint8_t>(i / 512U / 2U);
            px[i * 4U + 2U] = 200;
            px[i * 4U + 3U] = 255;
        }
        mv_image_set_pixels(image, 512, 512, 512 * 4, px.data(), false);
        mv_widget_set_size(image, 240.0f, 240.0f);

        mv_widget *notes = nullptr;
        mv_tab_view_add_page(tabs, "Notes", &notes);
        area = add(notes, MV_WIDGET_TEXT_AREA, "Notes");
        grow(area);
        mv_widget_set_size(area, 0.0f, 600.0f);
        mv_widget_set_text(area, notes_text().c_str());

        mv_widget *data = nullptr;
        mv_tab_view_add_page(tabs, "Data", &data);
        table = add(data, MV_WIDGET_TABLE, "Files");
        grow(table);
        mv_widget_set_size(table, 0.0f, 600.0f);
        mv_table_add_column(table, "Name", 200.0f);
        mv_table_add_column(table, "Size", 90.0f);
        mv_table_add_column(table, "Modified", 120.0f);
        mv_table_add_column(table, "Type", 0.0f);
        mv_table_set_source(table, kRows, cell_text, nullptr);

        const uint64_t t0 = now_ns();
        MV_CHECK_EQ(mv_ui_window_update(win), MV_OK);
        first_frame_ms = static_cast<double>(now_ns() - t0) / 1.0e6;
        mv_ui_window_reset_frame_stats(win);
        settle_font_reads();
    }

    // Cold fonts: the read-ahead started after the first frame (mv_font_prefetch)
    // doesn't wait for the disk, so let it land before the measured frames,
    // as it does while a person looks at the first frame. A frame that raises
    // the resident font pages after this read them itself.
    void settle_font_reads() const {
        if (!cold_fonts_) {
            return;
        }
        size_t last = font_pages_resident();
        int stable = 0;
        for (int i = 0; i < 300 && stable < 5; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            const size_t now = font_pages_resident();
            stable = now == last ? stable + 1 : 0;
            last = now;
        }
    }

    void begin(const char *widget) {
        finish();
        phases.push_back(Phase{widget, {}, {}, 0.0});
        phase_t0_ = now_ns();
    }
    void finish() {
        if (!phases.empty() && phase_t0_ != 0) {
            phases.back().seconds = static_cast<double>(now_ns() - phase_t0_) / 1.0e9;
        }
        phase_t0_ = 0;
    }

    uint32_t faces_open() const {
        mv_text_stats ts{};
        ts.struct_size = sizeof(ts);
        return mv_text_context_get_stats(mv_app_text_context(app), &ts) == MV_OK ? ts.face_count : 0U;
    }

    // Resident pages of the font files mapped into the process (Linux, with
    // MIYOV_BENCH_COLD_FONTS; 0 otherwise). Read outside the frame's time.
    // A frame that raises it read a font from disk.
    size_t font_pages_resident() const {
        size_t pages = 0;
#if defined(__linux__)
        if (!cold_fonts_) {
            return 0;
        }
        std::ifstream maps("/proc/self/maps");
        std::string line;
        std::vector<unsigned char> vec;
        while (std::getline(maps, line)) {
            const size_t slash = line.find('/');
            if (slash == std::string::npos) {
                continue;
            }
            std::string path = line.substr(slash);
            for (char &c : path) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            const auto ends_with = [&path](const char *ext) {
                const size_t n = std::strlen(ext);
                return path.size() >= n && path.compare(path.size() - n, n, ext) == 0;
            };
            if (!ends_with(".ttf") && !ends_with(".otf") && !ends_with(".ttc") && !ends_with(".otc")) {
                continue;
            }
            unsigned long begin = 0;
            unsigned long end = 0;
            if (std::sscanf(line.c_str(), "%lx-%lx", &begin, &end) != 2 || end <= begin) {
                continue;
            }
            const size_t page = 4096;
            vec.assign((end - begin + page - 1) / page, 0);
            // NOLINTNEXTLINE(performance-no-int-to-ptr): addresses from /proc/self/maps
            if (mincore(reinterpret_cast<void *>(begin), end - begin, vec.data()) != 0) {
                continue;
            }
            for (unsigned char v : vec) {
                pages += v & 1U;
            }
        }
#endif
        return pages;
    }

    void frame_after(const mv_event *e, bool count_latency) {
        const uint32_t faces_before = faces_open();
        const size_t font_pages_before = font_pages_resident();
        mv_ui_frame_stats before{};
        before.struct_size = sizeof(before);
        mv_ui_window_get_frame_stats(win, &before);
        const mv_bench::ThreadUse u0 = mv_bench::thread_use();
        const uint64_t t0 = now_ns();
        if (e != nullptr) {
            mv_ui_window_dispatch_event(win, e);
        }
        mv_ui_window_update(win);
        const uint64_t t1 = now_ns();
        const mv_bench::ThreadUse u1 = mv_bench::thread_use();
        mv_ui_frame_stats after{};
        after.struct_size = sizeof(after);
        mv_ui_window_get_frame_stats(win, &after);
        const uint32_t faces_after = faces_open();
        const size_t font_pages_after = font_pages_resident();
        Phase &p = phases.back();
        if (faces_after != faces_before) {
            ++frames_opening_fonts;
            std::printf("  font file opened: %-14s frame #%zu opened %u font file(s)\n", p.widget,
                        p.frames.ms.size() + 1U, faces_after - faces_before);
        }
        // Pages can also land here from the read-ahead, on a slow disk that
        // paused longer than settle_font_reads() waits. The frame read them
        // itself, or waited for them, only if its thread took a major page
        // fault or left the CPU.
        if (font_pages_after > font_pages_before && u1.major_faults == u0.major_faults && u1.switches == u0.switches) {
            std::printf("  late font read-ahead: %-14s %zu page(s) landed during frame #%zu, which didn't wait\n",
                        p.widget, font_pages_after - font_pages_before, p.frames.ms.size() + 1U);
        } else if (font_pages_after > font_pages_before) {
            ++frames_reading_fonts;
            std::printf("  font read from disk: %-14s frame #%zu read %zu page(s), %.2f ms\n", p.widget,
                        p.frames.ms.size() + 1U, font_pages_after - font_pages_before,
                        static_cast<double>(now_ns() - t0) / 1.0e6);
        }
        if (after.frames == before.frames) {
            return; // nothing changed on screen
        }
        const double lat_ms = static_cast<double>(after.last_present_ns - t0) / 1.0e6;
        const bool over = after.last_frame_ms >= kFrameBudgetMs || (count_latency && lat_ms > kLatencyBudgetMs);
        const double wall_ms = static_cast<double>(t1 - t0) / 1.0e6;
        if (mv_bench::os_stall(over, kFrameBudgetMs, wall_ms, u0, u1)) {
            // The OS took the thread away (a VM pause, another program): listed, not enforced.
            ++stalls;
            std::printf("  stalled by the OS: %-14s frame #%zu %.2f ms wall, %.2f ms on the CPU; not enforced\n",
                        p.widget, p.frames.ms.size() + 1U, wall_ms, u1.cpu_ms - u0.cpu_ms);
            return;
        }
        p.frames.add(after.last_frame_ms);
        if (over && u0.cpu_ms >= 0.0) {
            std::printf("  over budget: %-14s frame #%zu %.2f ms wall, %.2f ms on the CPU (counted)\n", p.widget,
                        p.frames.ms.size(), wall_ms, u1.cpu_ms - u0.cpu_ms);
            // Where the CPU time may have gone besides the frame's own work:
            // pages first touched (each a page fault, slow in some VMs) and
            // the hypervisor's steal while the frame ran.
            // (Linux only: Windows counts neither per thread.)
            if (u0.switches >= 0) {
                std::printf("    %ld minor page fault(s), %ld context switch(es)", u1.minor_faults - u0.minor_faults,
                            u1.switches - u0.switches);
                if (u0.steal_ms >= 0.0 && u1.steal_ms >= 0.0) {
                    std::printf(", host steal %.0f ms (all CPUs, 10 ms ticks)", u1.steal_ms - u0.steal_ms);
                }
                std::printf("\n");
            }
        }
        // Over-budget frames are always described (frame number in the phase, layout share,
        // damage, widgets painted), so a rare spike on CI shows where it went.
        if ((verbose_ && after.last_frame_ms > 4.0) || after.last_frame_ms >= kFrameBudgetMs) {
            std::printf("  slow frame: %-14s #%zu %6.2f ms (layout %.2f ms), damage %dx%d, %u widgets painted\n",
                        p.widget, p.frames.ms.size(), after.last_frame_ms, after.last_layout_ms,
                        after.last_damage.width, after.last_damage.height, after.last_widgets_painted);
        }
        if (count_latency) {
            p.latency.add(lat_ms);
        }
    }

    void key(uint32_t keycode, uint32_t mods = 0) {
        mv_event e{};
        e.struct_size = sizeof(e);
        e.type = MV_EVENT_KEY;
        e.data.key.keycode = keycode;
        e.data.key.modifiers = mods;
        e.data.key.pressed = true;
        frame_after(&e, true);
    }
    void text(const char *s) {
        mv_event e{};
        e.struct_size = sizeof(e);
        e.type = MV_EVENT_TEXT_INPUT;
        std::snprintf(e.data.text.utf8, sizeof(e.data.text.utf8), "%s", s);
        frame_after(&e, true);
    }
    void type(const char *s) {
        for (const char *c = s; *c != '\0';) {
            char ch[5] = {0};
            const auto lead = static_cast<unsigned char>(*c);
            const int len = lead < 0x80U ? 1 : lead < 0xE0U ? 2 : lead < 0xF0U ? 3 : 4;
            std::memcpy(ch, c, static_cast<size_t>(len));
            c += len;
            text(ch);
        }
    }
    void wheel(mv_widget *w, float notches) {
        mv_rect f{};
        mv_widget_get_frame(w, &f);
        mv_event m{};
        m.struct_size = sizeof(m);
        m.type = MV_EVENT_MOUSE_MOVE;
        m.data.mouse.position = mv_point{f.x + f.width * 0.5f, f.y + f.height * 0.5f};
        mv_ui_window_dispatch_event(win, &m);
        mv_event e{};
        e.struct_size = sizeof(e);
        e.type = MV_EVENT_MOUSE_WHEEL;
        e.data.wheel.delta_y = notches;
        frame_after(&e, true);
    }
    void show_page(double page) {
        mv_widget_set_value(tabs, page);
        frame_after(nullptr, false);
    }

    void run() {
        begin("MenuBar/Menu");
        for (int round = 0; round < 3; ++round) {
            for (uint32_t k : {MV_KEY_F, MV_KEY_E, MV_KEY_V, MV_KEY_H}) {
                key(k, MV_MOD_ALT);
                for (int i = 0; i < 10; ++i) {
                    key(MV_KEY_DOWN);
                }
                key(MV_KEY_RIGHT);
                key(MV_KEY_LEFT);
                key(MV_KEY_ESCAPE);
            }
            key(MV_KEY_F10);
            for (int i = 0; i < 8; ++i) {
                key(MV_KEY_RIGHT);
            }
            key(MV_KEY_I); // mnemonic of the first item
        }

        begin("TreeView");
        mv_widget_focus(tree);
        key(MV_KEY_HOME);
        key(MV_KEY_KP_MULTIPLY); // expands all 40 folders: 2,000 more rows
        for (int i = 0; i < 80; ++i) {
            key(MV_KEY_PAGE_DOWN);
        }
        key(MV_KEY_END);
        key(MV_KEY_HOME);
        for (int i = 0; i < 60; ++i) {
            key(MV_KEY_DOWN);
        }
        for (int i = 0; i < 20; ++i) {
            key(MV_KEY_RIGHT); // expand a file node, then into it
            key(MV_KEY_LEFT);
            key(MV_KEY_LEFT);
            key(MV_KEY_DOWN);
        }
        for (int i = 0; i < 30; ++i) {
            wheel(tree, i < 15 ? -3.0f : 3.0f);
        }

        begin("Splitter");
        mv_widget_focus(split);
        for (int i = 0; i < 40; ++i) {
            key(i < 20 ? MV_KEY_RIGHT : MV_KEY_LEFT);
        }
        key(MV_KEY_ENTER);
        key(MV_KEY_ENTER);
        key(MV_KEY_END);
        key(MV_KEY_HOME);
        mv_widget_set_value(split, 300.0);
        frame_after(nullptr, false);

        begin("TabView");
        mv_widget_focus(tabs); // the tab strip
        for (int i = 0; i < 12; ++i) {
            key(i < 6 ? MV_KEY_RIGHT : MV_KEY_LEFT);
        }
        for (int i = 0; i < 12; ++i) {
            key(MV_KEY_TAB, i < 6 ? MV_MOD_CTRL : MV_MOD_CTRL | MV_MOD_SHIFT);
            key(MV_KEY_PAGE_DOWN, MV_MOD_CTRL);
        }
        show_page(0.0);

        begin("ProgressBar");
        for (int i = 0; i <= 100; ++i) {
            mv_widget_set_value(progress, static_cast<double>(i));
            frame_after(nullptr, false);
        }
        mv_widget_focus(button);
        for (int i = 0; i < 40; ++i) {
            key(MV_KEY_SPACE); // the button's activation is wired below
        }

        begin("Tooltip");
        for (int i = 0; i < 30; ++i) {
            mv_widget_focus((i & 1) != 0 ? spin : button); // shown at once on keyboard focus
            frame_after(nullptr, false);
            key(MV_KEY_ESCAPE);
        }

        begin("SpinBox");
        mv_widget_focus(spin);
        for (int i = 0; i < 40; ++i) {
            key(i < 20 ? MV_KEY_UP : MV_KEY_DOWN);
        }
        for (int i = 0; i < 10; ++i) {
            key(MV_KEY_PAGE_UP);
        }
        type("4433");
        key(MV_KEY_ENTER);
        key(MV_KEY_HOME);
        key(MV_KEY_END);

        begin("DatePicker");
        mv_widget_focus(date);
        for (int i = 0; i < 5; ++i) {
            key(MV_KEY_DOWN, MV_MOD_ALT);
            for (int d = 0; d < 14; ++d) {
                key(static_cast<uint32_t>(d < 7 ? MV_KEY_RIGHT : MV_KEY_DOWN));
            }
            for (int m = 0; m < 6; ++m) {
                key(MV_KEY_PAGE_DOWN, m < 3 ? 0U : static_cast<uint32_t>(MV_MOD_SHIFT));
            }
            key(MV_KEY_HOME);
            key(MV_KEY_END);
            key(MV_KEY_ENTER);
        }
        for (int i = 0; i < 10; ++i) {
            key(MV_KEY_UP);
        }

        begin("ColorPicker");
        mv_widget_focus(color);
        for (int i = 0; i < 5; ++i) {
            key(MV_KEY_F4);
            for (int c = 0; c < 16; ++c) {
                key((c & 1) != 0 ? MV_KEY_DOWN : MV_KEY_RIGHT);
            }
            key(MV_KEY_ENTER);
        }

        begin("Image");
        for (int i = 0; i < 24; ++i) {
            mv_image_set_fit(image, static_cast<uint32_t>(i % 4));
            mv_widget_set_size(image, 160.0f + static_cast<float>(i * 10), 160.0f + static_cast<float>(i * 5));
            frame_after(nullptr, false); // resamples 512x512 for the new size
        }

        begin("TextArea");
        show_page(1.0);
        mv_widget_focus(area);
        key(MV_KEY_END, MV_MOD_CTRL);
        for (int i = 0; i < 6; ++i) {
            type("hello, world \xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 \xE4\xBD\xA0\xE5\xA5\xBD ");
            key(MV_KEY_ENTER);
        }
        for (int i = 0; i < 20; ++i) {
            key(MV_KEY_BACKSPACE);
        }
        for (int i = 0; i < 30; ++i) {
            key(MV_KEY_PAGE_UP);
        }
        for (int i = 0; i < 40; ++i) {
            key(MV_KEY_DOWN, (i & 1) != 0 ? static_cast<uint32_t>(MV_MOD_SHIFT) : 0U);
        }
        key(MV_KEY_HOME, MV_MOD_CTRL);
        key(MV_KEY_A, MV_MOD_CTRL);
        key(MV_KEY_C, MV_MOD_CTRL);
        key(MV_KEY_END, MV_MOD_CTRL);
        key(MV_KEY_V, MV_MOD_CTRL); // pastes the whole 20 KB document again
        for (int i = 0; i < 10; ++i) {
            key(MV_KEY_Z, MV_MOD_CTRL);
        }
        for (int i = 0; i < 3; ++i) {
            key(MV_KEY_Y, MV_MOD_CTRL);
        }
        for (int i = 0; i < 30; ++i) {
            wheel(area, i < 15 ? -3.0f : 3.0f);
        }
        text("\xE4\xBD\xA0\xE5\xA5\xBD");
        // The divider dragged with the keyboard while the long text shows:
        // every step rewraps the visible paragraphs at the new width.
        mv_widget_focus(split);
        for (int i = 0; i < 30; ++i) {
            key(i < 15 ? MV_KEY_RIGHT : MV_KEY_LEFT);
        }

        begin("Table");
        show_page(2.0);
        mv_widget_focus(table);
        for (int i = 0; i < 120; ++i) {
            key(MV_KEY_PAGE_DOWN);
        }
        key(MV_KEY_END, MV_MOD_CTRL);
        key(MV_KEY_HOME, MV_MOD_CTRL);
        for (int i = 0; i < 40; ++i) {
            key(i < 20 ? MV_KEY_DOWN : MV_KEY_RIGHT);
        }
        unsigned seed = 12345U;
        for (int i = 0; i < 60; ++i) {
            seed = seed * 1103515245U + 12345U;
            mv_table_scroll_to(table, (seed >> 8U) % kRows);
            frame_after(nullptr, false);
        }
        for (int i = 0; i < 30; ++i) {
            wheel(table, i < 15 ? -3.0f : 3.0f);
        }

        begin("Theme switch");
        for (int i = 0; i < 6; ++i) {
            show_page(static_cast<double>(i % 3));
            mv_app_set_color_scheme(app, (i & 1) != 0 ? MV_COLOR_SCHEME_DARK : MV_COLOR_SCHEME_LIGHT);
            frame_after(nullptr, false);
        }
        finish();
    }

    void report(const char *name) {
        std::printf("%s: first frame %.2f ms (fonts and shaping), budgets: frame < %.1f ms, input -> present <= "
                    "%.1f ms\n",
                    name, first_frame_ms, kFrameBudgetMs, kLatencyBudgetMs);
        std::printf("  %-14s %7s %9s %9s %9s %9s %8s\n", "widget", "frames", "median", "worst", "latency",
                    "lat.worst", "time");
        const std::string path = mv_test::test_env("MIYOV_BENCH_REPORT");
        std::ofstream out;
        if (!path.empty()) {
            out.open(path, std::ios::app);
        }
        size_t frames = 0;
        for (const Phase &p : phases) {
            frames += p.frames.ms.size();
            std::printf("  %-14s %7zu %6.2f ms %6.2f ms %6.2f ms %6.2f ms %6.2f s\n", p.widget, p.frames.ms.size(),
                        p.frames.pct(0.5), p.frames.worst(), p.latency.pct(0.5), p.latency.worst(), p.seconds);
            if (out) {
                char row[320];
                std::snprintf(row, sizeof(row),
                              "| widget pack %s, %s | %zu | %.2f ms | %.2f ms (p99) | %.2f ms | | %.1f ms%s; "
                              "input->present worst %.2f ms |\n",
                              name, p.widget, p.frames.ms.size(), p.frames.pct(0.5), p.frames.pct(0.99),
                              p.frames.worst(), kFrameBudgetMs, enforced() ? "" : " (report only)",
                              p.latency.worst());
                out << row;
            }
            // Every widget must actually have been drawn and driven.
            MV_CHECK(p.frames.ms.size() >= 5U);
            if (enforced()) {
                MV_CHECK(p.frames.worst() < kFrameBudgetMs);
                MV_CHECK(p.latency.worst() <= kLatencyBudgetMs);
                if (p.frames.worst() >= kFrameBudgetMs || p.latency.worst() > kLatencyBudgetMs) {
                    std::printf("  over budget: %s\n", p.widget);
                }
            }
        }
        MV_CHECK(frames > 1000U);
        MV_CHECK_EQ(frames_opening_fonts, size_t{0});
        MV_CHECK_EQ(frames_reading_fonts, size_t{0});
        if (enforced()) {
            MV_CHECK(stalls <= mv_bench::kMaxStalls);
        }
    }

  private:
    bool verbose_ = !mv_test::test_env("MIYOV_BENCH_VERBOSE").empty();
    uint64_t phase_t0_ = 0;
};

void on_upload(mv_widget *, uint32_t, void *userdata) {
    auto *bar = static_cast<mv_widget *>(userdata);
    const double v = mv_widget_get_value(bar);
    mv_widget_set_value(bar, v >= 100.0 ? 0.0 : v + 1.0);
}

} // namespace

int main() {
    const std::string scale = mv_test::test_env("MIYOV_SCALE");
    const std::string name = std::string("scale ") + (!scale.empty() ? scale : std::string("1"));
    {
        Bench b;
        b.build();
        mv_widget_connect(b.button, MV_WIDGET_EVENT_ACTIVATE, on_upload, b.progress, nullptr);
        b.run();
        b.report(name.c_str());
    }
    MV_TEST_MAIN_END();
}
