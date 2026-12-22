// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Phase 6 performance budgets for widget pack 2 and the app features,
// measured headless on the software renderer like bench_widget_pack: one
// window holding a Toolbar, a StatusBar, a GroupBox and a Card, an Expander
// and an Accordion, a Hyperlink, a busy Spinner, a Toast, Separators, an
// editable ComboBox and a Calendar, plus a 5,000-row model shown by a
// filtered table, each used with the keyboard in its own phase, then
// animations and transitions frame by frame (16 ms steps), language,
// accent, font size and theme switches. For every phase:
//
//   frames    worst frame < 16.7 ms
//   latency   input event handed to the window -> frame presented, for
//             input that changes what is drawn: worst <= 16.7 ms
//
// As in bench_widget_pack: the first frame is reported, not judged (it
// loads the fonts of every script the languages use); frames the OS took
// the thread away from are listed and left out (bench_thread_use.hpp); no
// measured frame may open a font file, and with VEXEL_BENCH_COLD_FONTS
// (Linux) none may read one from disk. Budgets are enforced with
// VEXEL_BENCH_ENFORCE unless VEXEL_BENCH_REPORT_ONLY is set; VEXEL_SCALE sets
// the display scale; VEXEL_BENCH_VERBOSE lists frames over 4 ms.

#include "bench_thread_use.hpp"
#include "vx_test.hpp"

#include <vexel/vexel.h>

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
constexpr uint32_t kRows = 5000;

// A function, not a constant: MSVC /W4 rejects "if (constant && ...)".
bool enforced() {
#if defined(VEXEL_BENCH_ENFORCE)
    return vx_test::test_env("VEXEL_BENCH_REPORT_ONLY").empty();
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

vx_widget *add(vx_widget *parent, uint32_t kind, const char *text = nullptr) {
    vx_widget *w = nullptr;
    VX_CHECK_EQ(vx_widget_create(parent, kind, &w), VX_OK);
    if (w != nullptr && text != nullptr) {
        vx_widget_set_text(w, text);
    }
    return w;
}

void grow(vx_widget *w) {
    vx_layout_style st{};
    vx_widget_get_style(w, &st);
    st.flex_grow = 1.0f;
    st.flex_shrink = 1.0f;
    st.align_self = VX_ALIGN_STRETCH;
    vx_widget_set_style(w, &st);
}

const char *const kFolders[] = {"src", "include", "docs", "tests", "examples", "assets", "tools", "bindings"};
const char *const kExtensions[] = {".cpp", ".h", ".md", ".py", ".png", ".json"};
const char *const kLocales[] = {"en", "de", "fr", "ru", "uz"};

struct Tr {
    const char *msgid;
    const char *de;
    const char *fr;
    const char *ru;
    const char *uz;
};

// The labels of the window in the five languages the bench switches between.
const Tr kTr[] = {
    {"Save", "Speichern", "Enregistrer", "\xD0\xA1\xD0\xBE\xD1\x85\xD1\x80\xD0\xB0\xD0\xBD\xD0\xB8\xD1\x82\xD1\x8C",
     "Saqlash"},
    {"Open", "\xC3\x96" "ffnen", "Ouvrir", "\xD0\x9E\xD1\x82\xD0\xBA\xD1\x80\xD1\x8B\xD1\x82\xD1\x8C", "Ochish"},
    {"Shipping", "Versand", "Livraison", "\xD0\x94\xD0\xBE\xD1\x81\xD1\x82\xD0\xB0\xD0\xB2\xD0\xBA\xD0\xB0",
     "Yetkazish"},
    {"Details", "Details", "D\xC3\xA9tails", "\xD0\x9F\xD0\xBE\xD0\xB4\xD1\x80\xD0\xBE\xD0\xB1\xD0\xBD\xD0\xB5\xD0\xB5",
     "Tafsilotlar"},
    {"Ready", "Bereit", "Pr\xC3\xAAt", "\xD0\x93\xD0\xBE\xD1\x82\xD0\xBE\xD0\xB2\xD0\xBE", "Tayyor"},
    {"Language", "Sprache", "Langue", "\xD0\xAF\xD0\xB7\xD1\x8B\xD0\xBA", "Til"},
};

class Bench {
  public:
    vx_app *app = nullptr;
    vx_ui_window *win = nullptr;
    vx_widget *toolbar = nullptr;
    vx_widget *status = nullptr;
    vx_widget *group = nullptr;
    vx_widget *card = nullptr;
    vx_widget *expander = nullptr;
    vx_widget *accordion = nullptr;
    vx_widget *link = nullptr;
    vx_widget *other = nullptr; // a button next to the link
    vx_widget *spinner = nullptr;
    vx_widget *toast = nullptr;
    vx_widget *separator = nullptr;
    vx_widget *combo = nullptr;
    vx_widget *calendar = nullptr;
    vx_widget *search = nullptr;
    vx_widget *table = nullptr;
    vx_model *model = nullptr;
    vx_signal *query = nullptr;
    double first_frame_ms = 0.0;
    std::vector<Phase> phases;
    size_t frames_opening_fonts = 0;
    size_t frames_reading_fonts = 0;
    size_t stalls = 0;
    bool cold_fonts_ = !vx_test::test_env("VEXEL_BENCH_COLD_FONTS").empty();

    Bench() = default;
    ~Bench() { vx_app_destroy(app); }
    Bench(const Bench &) = delete;
    Bench &operator=(const Bench &) = delete;

    vx_widget *add_key(vx_widget *parent, uint32_t kind, const char *msgid) {
        vx_widget *w = add(parent, kind);
        vx_widget_set_text_key(w, nullptr, msgid);
        return w;
    }

    void build() {
        vx_app_desc ad{};
        ad.struct_size = sizeof(ad);
        ad.name = "bench_widget_pack2";
        ad.chrome = VX_CHROME_WIN11;
        VX_CHECK_EQ(vx_app_create(&ad, &app), VX_OK);
        for (const Tr &t : kTr) {
            vx_app_add_translation(app, "de", nullptr, t.msgid, t.de);
            vx_app_add_translation(app, "fr", nullptr, t.msgid, t.fr);
            vx_app_add_translation(app, "ru", nullptr, t.msgid, t.ru);
            vx_app_add_translation(app, "uz", nullptr, t.msgid, t.uz);
        }
        vx_app_set_locale(app, "en");
        vx_ui_window_desc wd{};
        wd.struct_size = sizeof(wd);
        wd.title = "bench";
        wd.width = 1280;
        wd.height = 900;
        wd.chrome = VX_CHROME_APP_DEFAULT;
        VX_CHECK_EQ(vx_ui_window_create(app, &wd, &win), VX_OK);
        vx_widget *root = vx_ui_window_root(win);

        toolbar = add(root, VX_WIDGET_TOOLBAR);
        vx_widget_set_accessible_label(toolbar, "Main");
        add_key(toolbar, VX_WIDGET_BUTTON, "Open");
        add_key(toolbar, VX_WIDGET_BUTTON, "Save");
        separator = add(toolbar, VX_WIDGET_SEPARATOR);
        for (const char *t : {"Cut", "Copy", "Paste", "Undo", "Redo"}) {
            add(toolbar, VX_WIDGET_BUTTON, t);
        }
        add(toolbar, VX_WIDGET_TOGGLE, "Bold");

        vx_widget *body = add(root, VX_WIDGET_ROW);
        grow(body);
        vx_widget *left = add(body, VX_WIDGET_COLUMN);
        vx_widget_set_size(left, 280.0f, 0.0f);
        // The scripts of the five languages, so their fonts load with the first frame.
        add(left, VX_WIDGET_LABEL,
            "\xD0\x93\xD0\xBE\xD1\x82\xD0\xBE\xD0\xB2\xD0\xBE \xC3\x96" "ffnen Pr\xC3\xAAt O'zbek");
        accordion = add(left, VX_WIDGET_ACCORDION);
        for (const char *t : {"Language", "Shipping", "Details"}) {
            vx_widget *section = nullptr;
            vx_accordion_add_section(accordion, nullptr, &section);
            vx_widget_set_text_key(section, nullptr, t);
            for (int i = 0; i < 3; ++i) {
                char line[48];
                std::snprintf(line, sizeof(line), "%s option %d", t, i + 1);
                add(section, VX_WIDGET_CHECKBOX, line);
            }
        }
        link = add(left, VX_WIDGET_HYPERLINK, "Project website");
        vx_hyperlink_set_url(link, "https://example.com/vexel");
        other = add(left, VX_WIDGET_BUTTON, "Help");
        group = add(left, VX_WIDGET_GROUP_BOX);
        vx_widget_set_text_key(group, nullptr, "Shipping");
        for (const char *t : {"Gift wrap", "Express", "Insurance", "Signature"}) {
            add(group, VX_WIDGET_CHECKBOX, t);
        }

        vx_widget *mid = add(body, VX_WIDGET_COLUMN);
        vx_widget_set_size(mid, 340.0f, 0.0f);
        card = add_key(mid, VX_WIDGET_CARD, "Shipping");
        vx_widget_set_transition(card, VX_TRANSITION_SLIDE_UP, 220, VX_EASE_STANDARD);
        add(card, VX_WIDGET_LABEL, "Country");
        combo = add(card, VX_WIDGET_COMBO_BOX);
        vx_widget_set_accessible_label(combo, "Country");
        for (const char *c : {"Uzbekistan", "Ukraine", "United Kingdom", "United States", "Germany", "France",
                              "Kazakhstan", "Kyrgyzstan", "Tajikistan", "Turkey", "Turkmenistan", "Uruguay"}) {
            vx_widget_add_item(combo, c);
        }
        calendar = add(card, VX_WIDGET_CALENDAR);
        expander = add_key(card, VX_WIDGET_EXPANDER, "Details");
        for (const char *t : {"Leave at the door", "Call before delivery", "Weekend delivery"}) {
            add(expander, VX_WIDGET_CHECKBOX, t);
        }

        vx_widget *right = add(body, VX_WIDGET_COLUMN);
        grow(right);
        vx_widget *head = add(right, VX_WIDGET_ROW);
        add(head, VX_WIDGET_LABEL, "Files");
        spinner = add(head, VX_WIDGET_SPINNER, "Indexing");
        vx_widget_set_value(spinner, 0.0);
        search = add(right, VX_WIDGET_TEXT_INPUT);
        vx_widget_set_accessible_label(search, "Filter files");
        VX_CHECK_EQ(vx_signal_create_text(app, "", &query), VX_OK);
        vx_widget_bind(search, VX_WIDGET_PROP_TEXT, query);
        VX_CHECK_EQ(vx_model_create(app, 3, &model), VX_OK);
        vx_model_set_column_title(model, 0, "Name");
        vx_model_set_column_title(model, 1, "Folder");
        vx_model_set_column_title(model, 2, "Size");
        for (uint32_t i = 0; i < kRows; ++i) {
            char name[64];
            char size[32];
            std::snprintf(name, sizeof(name), "file_%04u%s", i, kExtensions[i % 6]);
            std::snprintf(size, sizeof(size), "%u", (i * 7919U) % 100000U);
            const char *cells[3] = {name, kFolders[i % 8], size};
            vx_model_insert_row(model, 0, SIZE_MAX, cells, 3, nullptr);
        }
        vx_model_set_filter(model, query, -1);
        table = add(right, VX_WIDGET_TABLE);
        grow(table);
        vx_widget_set_size(table, 0.0f, 600.0f);
        vx_widget_set_model(table, model);

        status = add(root, VX_WIDGET_STATUS_BAR);
        vx_widget_set_text_key(status, nullptr, "Ready");
        add(status, VX_WIDGET_LABEL, "5,000 files");
        add(status, VX_WIDGET_SEPARATOR);
        add(status, VX_WIDGET_LABEL, "UTF-8");
        toast = add(root, VX_WIDGET_TOAST);

        const uint64_t t0 = now_ns();
        VX_CHECK_EQ(vx_ui_window_update(win), VX_OK);
        first_frame_ms = static_cast<double>(now_ns() - t0) / 1.0e6;
        vx_ui_window_reset_frame_stats(win);
        settle_font_reads();
    }

    // Cold fonts: the read-ahead started after the first frame (vx_font_prefetch)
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
        vx_text_stats ts{};
        ts.struct_size = sizeof(ts);
        return vx_text_context_get_stats(vx_app_text_context(app), &ts) == VX_OK ? ts.face_count : 0U;
    }

    // Resident pages of the font files mapped into the process (Linux, with
    // VEXEL_BENCH_COLD_FONTS; 0 otherwise). Read outside the frame's time.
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

    void frame_after(const vx_event *e, bool count_latency) {
        const uint32_t faces_before = faces_open();
        const size_t font_pages_before = font_pages_resident();
        vx_ui_frame_stats before{};
        before.struct_size = sizeof(before);
        vx_ui_window_get_frame_stats(win, &before);
        const vx_bench::ThreadUse u0 = vx_bench::thread_use();
        const uint64_t t0 = now_ns();
        if (e != nullptr) {
            vx_ui_window_dispatch_event(win, e);
        }
        vx_ui_window_update(win);
        const uint64_t t1 = now_ns();
        const vx_bench::ThreadUse u1 = vx_bench::thread_use();
        vx_ui_frame_stats after{};
        after.struct_size = sizeof(after);
        vx_ui_window_get_frame_stats(win, &after);
        const uint32_t faces_after = faces_open();
        const size_t font_pages_after = font_pages_resident();
        Phase &p = phases.back();
        if (faces_after != faces_before) {
            ++frames_opening_fonts;
            std::printf("  font file opened: %-14s frame #%zu opened %u font file(s)\n", p.widget,
                        p.frames.ms.size() + 1U, faces_after - faces_before);
        }
        if (font_pages_after > font_pages_before) {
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
        if (vx_bench::os_stall(over, kFrameBudgetMs, wall_ms, u0, u1)) {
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
        vx_event e{};
        e.struct_size = sizeof(e);
        e.type = VX_EVENT_KEY;
        e.data.key.keycode = keycode;
        e.data.key.modifiers = mods;
        e.data.key.pressed = true;
        frame_after(&e, true);
    }
    void text(const char *s) {
        vx_event e{};
        e.struct_size = sizeof(e);
        e.type = VX_EVENT_TEXT_INPUT;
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
    void wheel(vx_widget *w, float notches) {
        vx_rect f{};
        vx_widget_get_frame(w, &f);
        vx_event m{};
        m.struct_size = sizeof(m);
        m.type = VX_EVENT_MOUSE_MOVE;
        m.data.mouse.position = vx_point{f.x + f.width * 0.5f, f.y + f.height * 0.5f};
        vx_ui_window_dispatch_event(win, &m);
        vx_event e{};
        e.struct_size = sizeof(e);
        e.type = VX_EVENT_MOUSE_WHEEL;
        e.data.wheel.delta_y = notches;
        frame_after(&e, true);
    }
    // One 16 ms step of the animation clock, then the frame it causes.
    void tick(int steps) {
        for (int i = 0; i < steps; ++i) {
            vx_app_advance_animations(app, 16);
            frame_after(nullptr, false);
        }
    }

    void run() {
        begin("Toolbar");
        vx_widget_focus(vx_widget_child_at(toolbar, 0));
        for (int round = 0; round < 4; ++round) {
            for (int i = 0; i < 9; ++i) {
                key(round % 2 == 0 ? VX_KEY_RIGHT : VX_KEY_LEFT);
            }
            key(VX_KEY_END);
            key(VX_KEY_HOME);
        }
        for (int i = 0; i < 6; ++i) {
            key(VX_KEY_END);
            key(VX_KEY_SPACE); // the Bold toggle
        }

        begin("StatusBar");
        for (int i = 0; i < 40; ++i) {
            char line[64];
            std::snprintf(line, sizeof(line), "Indexed %d of 5,000 files", (i + 1) * 125);
            vx_widget_set_text(status, line);
            frame_after(nullptr, false);
        }

        begin("GroupBox/Card");
        vx_widget_focus(vx_widget_child_at(group, 0));
        for (int i = 0; i < 24; ++i) {
            key(VX_KEY_SPACE);
            key(VX_KEY_TAB, i % 8 < 4 ? 0U : static_cast<uint32_t>(VX_MOD_SHIFT));
        }
        for (int i = 0; i < 10; ++i) {
            vx_widget_set_text(card, (i & 1) != 0 ? "Delivery" : "Shipping");
            frame_after(nullptr, false);
        }

        begin("Expander");
        vx_widget_focus(expander);
        for (int i = 0; i < 6; ++i) {
            key(VX_KEY_SPACE);
            tick(16); // its open / close animation, frame by frame
        }

        begin("Accordion");
        vx_widget_focus(vx_widget_child_at(accordion, 0));
        for (int round = 0; round < 4; ++round) {
            for (int i = 0; i < 3; ++i) {
                key(VX_KEY_SPACE);
                tick(4);
                key(round % 2 == 0 ? VX_KEY_DOWN : VX_KEY_UP);
            }
            key(VX_KEY_HOME);
            key(VX_KEY_END);
        }

        begin("Hyperlink");
        for (int i = 0; i < 30; ++i) {
            vx_widget_focus((i & 1) != 0 ? other : link);
            frame_after(nullptr, false);
        }

        begin("Spinner");
        vx_widget_set_value(spinner, 1.0);
        frame_after(nullptr, false);
        tick(60);
        vx_widget_set_value(spinner, 0.0);
        frame_after(nullptr, false);

        begin("Toast");
        for (int i = 0; i < 4; ++i) {
            vx_toast_set_action(toast, "Undo");
            vx_toast_show(toast, i % 2 == 0 ? "Saved" : "Moved 12 files to Archive", 4000, false);
            frame_after(nullptr, false);
            tick(16); // slides in
            key(VX_KEY_F6);
            key(VX_KEY_ESCAPE);
            tick(16); // and out
        }

        begin("Separator");
        for (int i = 0; i < 20; ++i) {
            vx_widget_set_visible(separator, (i & 1) != 0);
            frame_after(nullptr, false);
        }

        begin("ComboBox");
        vx_widget_focus(combo);
        for (int round = 0; round < 4; ++round) {
            type(round % 2 == 0 ? "U" : "Tu");
            key(VX_KEY_DOWN);
            key(VX_KEY_DOWN);
            key(VX_KEY_UP);
            key(VX_KEY_ENTER);
            key(VX_KEY_A, VX_MOD_CTRL);
            key(VX_KEY_BACKSPACE);
            key(VX_KEY_DOWN, VX_MOD_ALT); // every item
            for (int i = 0; i < 12; ++i) {
                key(VX_KEY_DOWN);
            }
            key(VX_KEY_ESCAPE);
        }

        begin("Calendar");
        vx_widget_focus(calendar);
        for (int round = 0; round < 4; ++round) {
            for (int d = 0; d < 14; ++d) {
                key(static_cast<uint32_t>(d < 7 ? VX_KEY_RIGHT : VX_KEY_DOWN));
            }
            for (int m = 0; m < 6; ++m) {
                key(VX_KEY_PAGE_DOWN, m < 3 ? 0U : static_cast<uint32_t>(VX_MOD_SHIFT));
            }
            key(VX_KEY_HOME);
            key(VX_KEY_END);
            key(VX_KEY_ENTER);
        }

        begin("Animations");
        for (int i = 0; i < 6; ++i) {
            vx_widget_animate(toolbar, VX_ANIMATE_OPACITY, (i & 1) != 0 ? 1.0 : 0.4, 200, VX_EASE_OUT, nullptr);
            vx_widget_animate(card, VX_ANIMATE_TRANSLATE_X, (i & 1) != 0 ? 0.0 : 40.0, 200, VX_EASE_STANDARD,
                              nullptr);
            tick(14);
        }

        begin("Transitions");
        for (int i = 0; i < 4; ++i) {
            vx_widget_set_visible(card, (i & 1) != 0); // slides out, then back in
            tick(16);
        }

        begin("Model/Table");
        vx_widget_focus(search);
        for (int round = 0; round < 3; ++round) {
            type("_00");
            key(VX_KEY_BACKSPACE);
            key(VX_KEY_BACKSPACE);
            key(VX_KEY_BACKSPACE);
        }
        vx_widget_focus(table);
        for (int i = 0; i < 60; ++i) {
            key(VX_KEY_PAGE_DOWN);
        }
        key(VX_KEY_END, VX_MOD_CTRL);
        key(VX_KEY_HOME, VX_MOD_CTRL);
        for (int i = 0; i < 4; ++i) {
            vx_model_sort(model, i % 3, (i & 1) != 0);
            frame_after(nullptr, false);
        }
        vx_model_sort(model, -1, false);
        frame_after(nullptr, false);
        for (uint32_t i = 0; i < 40; ++i) {
            char cell[32];
            std::snprintf(cell, sizeof(cell), "%u", i * 13U);
            vx_model_set_cell(model, vx_model_visible_at(model, i % 20U), 2, cell);
            frame_after(nullptr, false);
        }

        begin("Language switch");
        for (int round = 0; round < 3; ++round) {
            for (const char *l : kLocales) {
                vx_app_set_locale(app, l);
                frame_after(nullptr, false);
            }
        }
        vx_app_set_locale(app, "en");
        frame_after(nullptr, false);

        begin("Theme switch");
        const vx_color accents[] = {{0.85f, 0.20f, 0.45f, 1.0f}, {0.10f, 0.55f, 0.35f, 1.0f},
                                    {0.95f, 0.55f, 0.10f, 1.0f}};
        for (int i = 0; i < 6; ++i) {
            vx_app_set_accent_color(app, &accents[i % 3]);
            frame_after(nullptr, false);
            vx_app_set_color_scheme(app, (i & 1) != 0 ? VX_COLOR_SCHEME_DARK : VX_COLOR_SCHEME_LIGHT);
            frame_after(nullptr, false);
        }
        vx_app_set_accent_color(app, nullptr);
        frame_after(nullptr, false);
        finish();
    }

    void report(const char *name) {
        std::printf("%s: first frame %.2f ms (fonts and shaping), budgets: frame < %.1f ms, input -> present <= "
                    "%.1f ms\n",
                    name, first_frame_ms, kFrameBudgetMs, kLatencyBudgetMs);
        std::printf("  %-14s %7s %9s %9s %9s %9s %8s\n", "widget", "frames", "median", "worst", "latency",
                    "lat.worst", "time");
        const std::string path = vx_test::test_env("VEXEL_BENCH_REPORT");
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
                              "| widget pack 2 %s, %s | %zu | %.2f ms | %.2f ms (p99) | %.2f ms | | %.1f ms%s; "
                              "input->present worst %.2f ms |\n",
                              name, p.widget, p.frames.ms.size(), p.frames.pct(0.5), p.frames.pct(0.99),
                              p.frames.worst(), kFrameBudgetMs, enforced() ? "" : " (report only)",
                              p.latency.worst());
                out << row;
            }
            // Every widget must actually have been drawn and driven.
            VX_CHECK(p.frames.ms.size() >= 5U);
            if (enforced()) {
                VX_CHECK(p.frames.worst() < kFrameBudgetMs);
                VX_CHECK(p.latency.worst() <= kLatencyBudgetMs);
                if (p.frames.worst() >= kFrameBudgetMs || p.latency.worst() > kLatencyBudgetMs) {
                    std::printf("  over budget: %s\n", p.widget);
                }
            }
        }
        VX_CHECK(frames > 600U);
        VX_CHECK_EQ(frames_opening_fonts, size_t{0});
        VX_CHECK_EQ(frames_reading_fonts, size_t{0});
        if (enforced()) {
            VX_CHECK(stalls <= vx_bench::kMaxStalls);
        }
    }

  private:
    bool verbose_ = !vx_test::test_env("VEXEL_BENCH_VERBOSE").empty();
    uint64_t phase_t0_ = 0;
};

} // namespace

int main() {
    const std::string scale = vx_test::test_env("VEXEL_SCALE");
    const std::string name = std::string("scale ") + (!scale.empty() ? scale : std::string("1"));
    {
        Bench b;
        b.build();
        b.run();
        b.report(name.c_str());
    }
    VX_TEST_MAIN_END();
}
