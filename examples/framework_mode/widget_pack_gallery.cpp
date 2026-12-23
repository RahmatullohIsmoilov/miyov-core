// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Framework mode (Layer 2): the 12 widgets of the Phase 4 core widget pack
// in one window, built only on the public headers and run by mv_app_run():
//
//   * MenuBar / Menu: F10 or Alt opens the bar, Alt+F/E/V/H a menu, item
//     mnemonics and shortcuts (Ctrl+N, Ctrl+S, Ctrl+D, ...),
//   * Splitter: a project TreeView on the left (virtualized, thousands of
//     nodes) and a TabView on the right; the divider moves with the arrow
//     keys when it has focus,
//   * TabView pages: "Controls" (ProgressBar, SpinBox / NumberInput with a
//     Tooltip, DatePicker, ColorPicker, Image), "Notes" (multi-line
//     TextArea) and "Data" (a 100,000-row Table),
//   * every widget is reachable with Tab and published to screen readers
//     (Narrator / NVDA, Orca).
//
// Usage: widget_pack_gallery [--frames N] [--startup] [--rows N]
//                            [--measure-idle S] [--measure-load S]
//                            [--chrome NAME]
//   --frames N         quit after N presented frames (CI smoke test)
//   --startup          exit as soon as the first frame is presented
//   --rows N           rows in the table (default 100000)
//   --measure-idle S   after the first frame and a settle, idle S seconds,
//                      then print CPU, wakeups of all threads and private
//                      memory; exit 3 if over budget (< 20 MB private
//                      working set, ~0% CPU, <= 1 wakeup per second)
//   --measure-load S   use every widget with the keyboard (open each menu,
//                      expand the whole tree and page through it, page the
//                      table to its end, type and undo in the text area,
//                      open the calendar and the palette, move the
//                      splitter, switch tabs, show the tooltip), settle,
//                      then measure S seconds: private memory < 30 MB and
//                      the idle CPU and wakeup budgets again; exit 3 if over
//   --chrome NAME      macos | win11 | linux | native (default: per OS)

#include <miyov/miyov.h>

#include "../common/process_probe.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

constexpr double kIdleMemoryBudgetMb = 20.0;
constexpr double kLoadMemoryBudgetMb = 30.0;
constexpr double kIdleCpuBudget = 0.005; // fraction of one core
constexpr double kWakeupsPerSecond = 1.0;

constexpr const char *kTitle = "MiyovUI Widget Pack";

// Tree: kFolders top-level folders of kFilesPerFolder files each.
constexpr int kFolders = 40;
constexpr int kFilesPerFolder = 50;

struct Options {
    long frames = -1;
    bool startup = false;
    size_t rows = 100000;
    double measure_idle = 0.0;
    double measure_load = 0.0;
    uint32_t chrome = MV_CHROME_APP_DEFAULT;
};

struct Gallery {
    Options opt;
    mv_app *app = nullptr;
    mv_ui_window *win = nullptr;
    mv_widget *status = nullptr;
    mv_widget *menu_bar = nullptr;
    mv_widget *file_menu = nullptr;
    mv_widget *view_menu = nullptr;
    mv_widget *splitter = nullptr;
    mv_widget *tree = nullptr;
    mv_widget *tabs = nullptr;
    mv_widget *progress = nullptr;
    mv_widget *upload = nullptr;
    mv_widget *port = nullptr;
    mv_widget *date = nullptr;
    mv_widget *color = nullptr;
    mv_widget *image = nullptr;
    mv_widget *notes = nullptr;
    mv_widget *table = nullptr;
    uint32_t dark_item = 0;
    uint32_t status_item = 0;
    int exit_code = 0;

    // Measurement state.
    double cpu0 = 0.0;
    mv_probe::WakeupSnapshot wake0;
    Clock::time_point t0{};
    uint64_t frames0 = 0;
    uint64_t input0 = 0; // last_input_ns when the measurement began
    int attempts = 0;
    bool only_woken = false; // over budget by wakeups and nothing else
    int phase = 0;
};

Gallery *g_gallery = nullptr;

void set_status(const char *what, const char *detail = nullptr) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s%s%s", what, detail != nullptr ? ": " : "", detail != nullptr ? detail : "");
    mv_widget_set_text(g_gallery->status, buf);
}

// ---- data ----------------------------------------------------------------------------

const char *const kFolderNames[] = {"src", "include", "docs", "tests", "examples", "assets", "tools", "bindings"};
const char *const kExtensions[] = {".cpp", ".h", ".md", ".py", ".png", ".json"};
const char *const kTypes[] = {"C++ source", "Header", "Markdown", "Python", "Image", "JSON"};

size_t cell_text(size_t row, size_t column, char *buffer, size_t size, void *) {
    int n = 0;
    switch (column) {
    case 0:
        n = std::snprintf(buffer, size, "file_%06zu%s", row + 1, kExtensions[row % 6]);
        break;
    case 1:
        n = std::snprintf(buffer, size, "%zu KB", (row * 37U) % 9000U + 1U);
        break;
    case 2:
        n = std::snprintf(buffer, size, "2026-%02zu-%02zu", row % 12U + 1U, row % 28U + 1U);
        break;
    default:
        n = std::snprintf(buffer, size, "%s", kTypes[row % 6]);
        break;
    }
    return n < 0 ? 0U : static_cast<size_t>(n);
}

// A 96 x 96 picture drawn in code: a diagonal gradient with a ring.
std::vector<uint8_t> make_picture(int size) {
    std::vector<uint8_t> px(static_cast<size_t>(size) * static_cast<size_t>(size) * 4U);
    const float c = static_cast<float>(size) * 0.5f;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const float t = static_cast<float>(x + y) / static_cast<float>(2 * size);
            const float d = std::hypot(static_cast<float>(x) - c + 0.5f, static_cast<float>(y) - c + 0.5f);
            const bool ring = d > c * 0.55f && d < c * 0.75f;
            uint8_t *p = &px[(static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)) * 4U];
            p[0] = ring ? 255 : static_cast<uint8_t>(40.0f + 60.0f * t);
            p[1] = ring ? 255 : static_cast<uint8_t>(90.0f + 80.0f * t);
            p[2] = ring ? 255 : static_cast<uint8_t>(200.0f + 55.0f * t);
            p[3] = 255;
        }
    }
    return px;
}

// ---- callbacks -------------------------------------------------------------------

void on_file(mv_widget *w, uint32_t, void *) {
    static const char *names[] = {"New", "Open", "Save", "", "Quit"};
    const long i = std::lround(mv_widget_get_value(w));
    if (i == 4) {
        mv_app_quit(g_gallery->app, 0);
        return;
    }
    set_status("File", i >= 0 && i < 5 ? names[i] : "?");
}

void on_edit(mv_widget *w, uint32_t, void *) {
    static const char *names[] = {"Find", "Select all notes", "", "Word wrap"};
    const long i = std::lround(mv_widget_get_value(w));
    if (i == 1) {
        mv_widget_set_value(g_gallery->tabs, 1.0);
        mv_widget_focus(g_gallery->notes);
    }
    set_status("Edit", i >= 0 && i < 4 ? names[i] : "?");
}

void on_view(mv_widget *w, uint32_t, void *) {
    Gallery &g = *g_gallery;
    const auto i = static_cast<uint32_t>(std::lround(mv_widget_get_value(w)));
    if (i == g.dark_item) {
        const bool dark = mv_menu_is_item_checked(w, i);
        mv_app_set_color_scheme(g.app, dark ? MV_COLOR_SCHEME_DARK : MV_COLOR_SCHEME_LIGHT);
        set_status("Dark mode", dark ? "on" : "off");
    } else if (i == g.status_item) {
        mv_widget_set_visible(g.status, mv_menu_is_item_checked(w, i));
    } else {
        mv_widget_set_value(g.tabs, static_cast<double>(i - 3U));
    }
}

void on_help(mv_widget *, uint32_t, void *) { set_status("MiyovUI widget pack", "Phase 4"); }

void on_tree_change(mv_widget *w, uint32_t, void *) {
    const auto id = static_cast<uint32_t>(std::lround(mv_widget_get_value(w)));
    char text[128] = {0};
    mv_tree_view_get_node_text(w, id, text, sizeof(text));
    set_status("Selected", text);
}

void on_tree_activate(mv_widget *w, uint32_t, void *) {
    const auto id = static_cast<uint32_t>(std::lround(mv_widget_get_value(w)));
    char text[128] = {0};
    mv_tree_view_get_node_text(w, id, text, sizeof(text));
    set_status("Opened", text);
}

void on_tab(mv_widget *w, uint32_t, void *) {
    static const char *names[] = {"Controls", "Notes", "Data"};
    const long i = std::lround(mv_widget_get_value(w));
    set_status("Tab", i >= 0 && i < 3 ? names[i] : "?");
}

void on_upload(mv_widget *, uint32_t, void *) {
    Gallery &g = *g_gallery;
    double v = mv_widget_get_value(g.progress) + 10.0;
    if (v > 100.0) {
        v = 0.0;
    }
    mv_widget_set_value(g.progress, v);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.0f%%", v);
    set_status("Upload", buf);
}

void on_port(mv_widget *w, uint32_t, void *) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.0f", mv_widget_get_value(w));
    set_status("Port", buf);
}

void on_date(mv_widget *w, uint32_t, void *) {
    int32_t y = 0;
    uint32_t m = 0;
    uint32_t d = 0;
    mv_date_picker_get_date(w, &y, &m, &d);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02u-%02u", static_cast<int>(y), m, d);
    set_status("Due date", buf);
}

void on_color(mv_widget *w, uint32_t, void *) {
    mv_color c{};
    mv_color_picker_get_color(w, &c);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", static_cast<unsigned>(std::lround(c.r * 255.0f)),
                  static_cast<unsigned>(std::lround(c.g * 255.0f)), static_cast<unsigned>(std::lround(c.b * 255.0f)));
    set_status("Accent color", buf);
}

void on_table(mv_widget *w, uint32_t signal, void *) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "row %.0f", mv_widget_get_value(w) + 1.0);
    set_status(signal == MV_WIDGET_EVENT_ACTIVATE ? "Opened" : "Selected", buf);
}

bool quit(mv_ui_window *, uint32_t, void *) {
    mv_app_quit(g_gallery->app, 0);
    return true;
}

// ---- building the UI -----------------------------------------------------------------

mv_widget *add(mv_widget *parent, uint32_t kind, const char *text = nullptr) {
    mv_widget *w = nullptr;
    if (mv_widget_create(parent, kind, &w) != MV_OK) {
        std::fprintf(stderr, "widget_pack_gallery: cannot create widget %u\n", kind);
        std::exit(1);
    }
    if (text != nullptr) {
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

uint32_t menu_item(mv_widget *menu, const char *text, uint32_t key = 0, uint32_t mods = 0, uint32_t flags = 0) {
    uint32_t index = 0;
    mv_menu_add_item(menu, text, key, mods, flags, &index);
    return index;
}

void build_menus(Gallery &g, mv_widget *root) {
    g.menu_bar = add(root, MV_WIDGET_MENU_BAR, "Main menu");
    mv_menu_bar_add_menu(g.menu_bar, "&File", &g.file_menu);
    menu_item(g.file_menu, "&New", MV_KEY_N, MV_MOD_CTRL);
    menu_item(g.file_menu, "&Open\xE2\x80\xA6", MV_KEY_O, MV_MOD_CTRL);
    menu_item(g.file_menu, "&Save", MV_KEY_S, MV_MOD_CTRL);
    mv_menu_add_separator(g.file_menu, nullptr);
    menu_item(g.file_menu, "&Quit", MV_KEY_Q, MV_MOD_CTRL);
    mv_widget_connect(g.file_menu, MV_WIDGET_EVENT_ACTIVATE, on_file, nullptr, nullptr);

    mv_widget *edit = nullptr;
    mv_menu_bar_add_menu(g.menu_bar, "&Edit", &edit);
    menu_item(edit, "&Find\xE2\x80\xA6", MV_KEY_F, MV_MOD_CTRL, MV_MENU_ITEM_DISABLED);
    menu_item(edit, "Select &all notes");
    mv_menu_add_separator(edit, nullptr);
    menu_item(edit, "&Word wrap", 0, 0, MV_MENU_ITEM_CHECKABLE | MV_MENU_ITEM_CHECKED);
    mv_widget_connect(edit, MV_WIDGET_EVENT_ACTIVATE, on_edit, nullptr, nullptr);

    mv_menu_bar_add_menu(g.menu_bar, "&View", &g.view_menu);
    g.dark_item = menu_item(g.view_menu, "&Dark mode", MV_KEY_D, MV_MOD_CTRL, MV_MENU_ITEM_CHECKABLE);
    g.status_item =
        menu_item(g.view_menu, "&Status bar", 0, 0, MV_MENU_ITEM_CHECKABLE | MV_MENU_ITEM_CHECKED);
    mv_menu_add_separator(g.view_menu, nullptr);
    menu_item(g.view_menu, "&Controls", MV_KEY_1, MV_MOD_ALT);
    menu_item(g.view_menu, "&Notes", MV_KEY_2, MV_MOD_ALT);
    menu_item(g.view_menu, "D&ata", MV_KEY_3, MV_MOD_ALT);
    mv_widget_connect(g.view_menu, MV_WIDGET_EVENT_ACTIVATE, on_view, nullptr, nullptr);

    mv_widget *help = nullptr;
    mv_menu_bar_add_menu(g.menu_bar, "&Help", &help);
    menu_item(help, "&About MiyovUI", MV_KEY_F1, 0);
    mv_widget_connect(help, MV_WIDGET_EVENT_ACTIVATE, on_help, nullptr, nullptr);
}

void build_tree(Gallery &g, mv_widget *parent) {
    g.tree = add(parent, MV_WIDGET_TREE_VIEW, "Project");
    mv_widget_set_size(g.tree, 0.0f, 0.0f);
    grow(g.tree);
    char name[64];
    for (int f = 0; f < kFolders; ++f) {
        if (f < 8) {
            std::snprintf(name, sizeof(name), "%s", kFolderNames[f]);
        } else {
            std::snprintf(name, sizeof(name), "%s%d", kFolderNames[f % 8], f / 8 + 1);
        }
        uint32_t folder = 0;
        mv_tree_view_add_node(g.tree, 0, name, &folder);
        for (int i = 0; i < kFilesPerFolder; ++i) {
            std::snprintf(name, sizeof(name), "file_%02d%s", i + 1, kExtensions[(f + i) % 6]);
            mv_tree_view_add_node(g.tree, folder, name, nullptr);
        }
        if (f == 0) {
            mv_tree_view_set_expanded(g.tree, folder, true);
        }
    }
    mv_widget_connect(g.tree, MV_WIDGET_EVENT_CHANGE, on_tree_change, nullptr, nullptr);
    mv_widget_connect(g.tree, MV_WIDGET_EVENT_ACTIVATE, on_tree_activate, nullptr, nullptr);
}

mv_widget *labeled_row(mv_widget *page, const char *caption) {
    mv_widget *row = add(page, MV_WIDGET_ROW);
    mv_layout_style st{};
    st.struct_size = sizeof(st);
    mv_widget_get_layout_style(row, &st);
    st.align_items = MV_ALIGN_CENTER;
    st.column_gap = 12.0f;
    mv_widget_set_layout_style(row, &st);
    mv_widget *label = add(row, MV_WIDGET_LABEL, caption);
    mv_widget_set_size(label, 110.0f, 0.0f);
    return row;
}

void build_pages(Gallery &g, mv_widget *parent) {
    g.tabs = add(parent, MV_WIDGET_TAB_VIEW, "Sections");
    grow(g.tabs);

    // Controls.
    mv_widget *controls = nullptr;
    mv_tab_view_add_page(g.tabs, "Controls", &controls);

    mv_widget *row = labeled_row(controls, "Upload");
    g.progress = add(row, MV_WIDGET_PROGRESS_BAR, "Upload progress");
    mv_widget_set_size(g.progress, 200.0f, 0.0f);
    mv_widget_set_value(g.progress, 40.0);
    g.upload = add(row, MV_WIDGET_BUTTON, "Upload more");
    mv_widget_set_tooltip(g.upload, "Adds 10% to the upload progress");
    mv_widget_connect(g.upload, MV_WIDGET_EVENT_ACTIVATE, on_upload, nullptr, nullptr);

    row = labeled_row(controls, "Port");
    g.port = add(row, MV_WIDGET_NUMBER_INPUT, "Port");
    mv_widget_set_range(g.port, 1.0, 65535.0, 1.0);
    mv_widget_set_value(g.port, 8080.0);
    mv_widget_set_size(g.port, 140.0f, 0.0f);
    mv_widget_set_tooltip(g.port, "TCP port the server listens on");
    mv_widget_connect(g.port, MV_WIDGET_EVENT_CHANGE, on_port, nullptr, nullptr);

    row = labeled_row(controls, "Due date");
    g.date = add(row, MV_WIDGET_DATE_PICKER, "Due date");
    mv_date_picker_set_date(g.date, 2026, 12, 15);
    mv_widget_connect(g.date, MV_WIDGET_EVENT_CHANGE, on_date, nullptr, nullptr);

    row = labeled_row(controls, "Accent color");
    g.color = add(row, MV_WIDGET_COLOR_PICKER, "Accent color");
    mv_widget_connect(g.color, MV_WIDGET_EVENT_CHANGE, on_color, nullptr, nullptr);

    row = labeled_row(controls, "Picture");
    g.image = add(row, MV_WIDGET_IMAGE, "Blue gradient with a white ring");
    const std::vector<uint8_t> picture = make_picture(96);
    mv_image_set_pixels(g.image, 96, 96, 96 * 4, picture.data(), false);
    mv_image_set_fit(g.image, MV_IMAGE_FIT_CONTAIN);

    // Notes.
    mv_widget *notes_page = nullptr;
    mv_tab_view_add_page(g.tabs, "Notes", &notes_page);
    g.notes = add(notes_page, MV_WIDGET_TEXT_AREA); // its text is the content
    mv_widget_set_accessible_label(g.notes, "Notes");
    grow(g.notes);
    mv_widget_set_size(g.notes, 0.0f, 260.0f);
    mv_widget_set_text(g.notes, "Phase 4 notes\n"
                                "\n"
                                "Type here: Enter starts a new line, Ctrl+Z undoes, Ctrl+Y redoes,\n"
                                "Ctrl+C / Ctrl+V copy and paste, Ctrl+Enter submits.\n"
                                "Input methods (Pinyin, Japanese) compose in place.\n");

    // Data.
    mv_widget *data = nullptr;
    mv_tab_view_add_page(g.tabs, "Data", &data);
    g.table = add(data, MV_WIDGET_TABLE, "Files");
    grow(g.table);
    mv_widget_set_size(g.table, 0.0f, 300.0f);
    mv_table_add_column(g.table, "Name", 170.0f);
    mv_table_add_column(g.table, "Size", 80.0f);
    mv_table_add_column(g.table, "Modified", 100.0f);
    mv_table_add_column(g.table, "Type", 0.0f);
    mv_table_set_source(g.table, g.opt.rows, cell_text, nullptr);
    mv_widget_connect(g.table, MV_WIDGET_EVENT_CHANGE, on_table, nullptr, nullptr);
    mv_widget_connect(g.table, MV_WIDGET_EVENT_ACTIVATE, on_table, nullptr, nullptr);

    mv_widget_connect(g.tabs, MV_WIDGET_EVENT_CHANGE, on_tab, nullptr, nullptr);
}

void build(Gallery &g) {
    mv_widget *root = mv_ui_window_root(g.win);
    build_menus(g, root);
    add(root, MV_WIDGET_LABEL, "MiyovUI widget pack");

    g.splitter = add(root, MV_WIDGET_SPLITTER, "Project and sections");
    grow(g.splitter);
    mv_widget_set_value(g.splitter, 260.0);
    build_tree(g, g.splitter);
    build_pages(g, g.splitter);

    g.status = add(root, MV_WIDGET_LABEL, "Ready. F10 opens the menu, Tab moves between controls.");
    mv_ui_window_add_shortcut(g.win, MV_KEY_Q, MV_MOD_CTRL | MV_MOD_SHIFT, quit, nullptr, nullptr);
}

// ---- automation and budgets ----------------------------------------------------------

uint64_t frames_presented(Gallery &g) {
    mv_ui_frame_stats st{};
    st.struct_size = sizeof(st);
    mv_ui_window_get_frame_stats(g.win, &st);
    return st.frames;
}

void key(Gallery &g, uint32_t keycode, uint32_t mods = 0) {
    mv_event e{};
    e.struct_size = sizeof(e);
    e.type = MV_EVENT_KEY;
    e.data.key.keycode = keycode;
    e.data.key.modifiers = mods;
    e.data.key.pressed = true;
    mv_ui_window_dispatch_event(g.win, &e);
    mv_ui_window_update(g.win);
}

void type(Gallery &g, const char *text) {
    for (const char *c = text; *c != '\0'; ++c) {
        mv_event e{};
        e.struct_size = sizeof(e);
        e.type = MV_EVENT_TEXT_INPUT;
        e.data.text.utf8[0] = *c;
        mv_ui_window_dispatch_event(g.win, &e);
        mv_ui_window_update(g.win);
    }
}

void hover(Gallery &g, mv_widget *w) {
    mv_rect f{};
    mv_widget_get_frame(w, &f);
    mv_event e{};
    e.struct_size = sizeof(e);
    e.type = MV_EVENT_MOUSE_MOVE;
    e.data.mouse.position = mv_point{f.x + f.width * 0.5f, f.y + f.height * 0.5f};
    mv_ui_window_dispatch_event(g.win, &e);
    mv_ui_window_update(g.win);
}

// The framework releases an idle window's GPU device after
// MIYOV_GPU_IDLE_RELEASE_SECONDS (default 10, "off" = never). That release
// wakes threads and ends driver threads, so measure after it.
double settle_seconds() {
    double release = 10.0;
    std::string env;
#if defined(_MSC_VER)
    char *value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, "MIYOV_GPU_IDLE_RELEASE_SECONDS") == 0 && value != nullptr) {
        env = value;
    }
    std::free(value);
#else
    if (const char *value = std::getenv("MIYOV_GPU_IDLE_RELEASE_SECONDS")) {
        env = value;
    }
#endif
    if (env == "off") {
        release = -1.0;
    } else if (!env.empty()) {
        release = std::strtod(env.c_str(), nullptr);
    }
    return std::max(2.0, release + 1.5);
}

// Wakeups between two snapshots (see widget_gallery.cpp): Linux counts the
// process total, Windows adds up each live thread's own increase.
double wakeups_between(const mv_probe::WakeupSnapshot &a, const mv_probe::WakeupSnapshot &b) {
    if (!a.ok || !b.ok) {
        return 0.0;
    }
#if defined(_WIN32)
    uint64_t sum = 0;
    for (const auto &t : b.threads) {
        uint64_t before = 0;
        for (const auto &o : a.threads) {
            if (o.id == t.id) {
                before = o.switches;
            }
        }
        sum += t.switches >= before ? t.switches - before : 0U;
    }
    return static_cast<double>(sum);
#else
    return b.total >= a.total ? static_cast<double>(b.total - a.total) : 0.0;
#endif
}

void begin_measure(Gallery &g) {
    mv_ui_frame_stats st{};
    st.struct_size = sizeof(st);
    mv_ui_window_get_frame_stats(g.win, &st);
    g.frames0 = st.frames;
    g.input0 = st.last_input_ns;
    g.cpu0 = mv_probe::process_cpu_seconds();
    g.wake0 = mv_probe::wakeup_snapshot(false);
    g.t0 = Clock::now();
}

// Input reached the window during the measurement (the real window on
// Windows sits under the person's cursor): it was not idle, so the numbers
// say nothing about the budget. Returns true when that happened.
bool input_during_measure(Gallery &g) {
    mv_ui_frame_stats st{};
    st.struct_size = sizeof(st);
    mv_ui_window_get_frame_stats(g.win, &st);
    return st.last_input_ns != g.input0;
}

// Returns false if over budget. Both modes check the idle CPU and wakeup
// budgets: after heavy use the window must go back to sleep too.
bool end_measure(Gallery &g, double memory_budget_mb, const char *what) {
    const double secs = std::chrono::duration<double>(Clock::now() - g.t0).count();
    const double cpu = (mv_probe::process_cpu_seconds() - g.cpu0) / secs;
    const mv_probe::WakeupSnapshot wake1 = mv_probe::wakeup_snapshot(true);
    // The two timer wakeups that start and stop this measurement are ours.
    const double wakes = wakeups_between(g.wake0, wake1) - 1.0;
    double shared = 0.0;
    const double mem = mv_probe::resident_mb(&shared);
    const double per_s = std::max(0.0, wakes) / secs;
    std::printf("%s: %.1f s, CPU %.2f%%, wakeups %.2f/s, private memory %.1f MB (budget %.0f MB), "
                "shared %.1f MB\n",
                what, secs, cpu * 100.0, per_s, mem, memory_budget_mb, shared);
    const bool ok = mem >= 0.0 && mem < memory_budget_mb && cpu <= kIdleCpuBudget && per_s <= kWakeupsPerSecond;
    if (!ok) {
        std::printf("  memory read from the disk %llu times\n",
                    static_cast<unsigned long long>(wake1.page_reads - g.wake0.page_reads));
        for (const auto &t : wake1.threads) {
            uint64_t before = 0;
            for (const auto &b : g.wake0.threads) {
                if (b.id == t.id) {
                    before = b.switches;
                }
            }
            std::printf("  thread %lu %-20s wakeups %llu\n", t.id, t.name.c_str(),
                        static_cast<unsigned long long>(t.switches >= before ? t.switches - before : 0U));
        }
    }
    if (!ok) {
        mv_ui_frame_stats st{};
        st.struct_size = sizeof(st);
        mv_ui_window_get_frame_stats(g.win, &st);
        std::printf("  during the measurement: %llu frame(s) presented, %s\n",
                    static_cast<unsigned long long>(st.frames - g.frames0),
                    st.last_input_ns != g.input0 ? "mouse or keyboard input on the window (it was not idle)"
                                                 : "no mouse or keyboard input");
    }
    g.only_woken = !ok && mem >= 0.0 && mem < memory_budget_mb && cpu <= kIdleCpuBudget;
    std::printf("%s\n", ok ? "PASS" : "FAIL: over budget");
    return ok;
}

// Every widget of the pack, used with the keyboard the way a person would.
void exercise(Gallery &g) {
    // Menus: open each one with its mnemonic, walk its items, close.
    for (uint32_t k : {MV_KEY_F, MV_KEY_E, MV_KEY_V, MV_KEY_H}) {
        key(g, k, MV_MOD_ALT);
        for (int i = 0; i < 6; ++i) {
            key(g, MV_KEY_DOWN);
        }
        key(g, MV_KEY_ESCAPE);
    }
    key(g, MV_KEY_F10);
    for (int i = 0; i < 8; ++i) {
        key(g, MV_KEY_RIGHT);
    }
    key(g, MV_KEY_ESCAPE);
    key(g, MV_KEY_ESCAPE);
    key(g, MV_KEY_D, MV_MOD_CTRL); // dark mode on and off through the menu shortcut
    key(g, MV_KEY_D, MV_MOD_CTRL);

    // Tree: expand every folder, page to the end and back, collapse.
    mv_widget_focus(g.tree);
    key(g, MV_KEY_HOME);
    key(g, MV_KEY_KP_MULTIPLY);
    for (int i = 0; i < 120; ++i) {
        key(g, MV_KEY_PAGE_DOWN);
    }
    key(g, MV_KEY_END);
    key(g, MV_KEY_LEFT);
    key(g, MV_KEY_LEFT);
    for (int i = 0; i < 40; ++i) {
        key(g, MV_KEY_PAGE_UP);
    }
    key(g, MV_KEY_HOME);
    for (int f = 0; f < kFolders; ++f) {
        key(g, MV_KEY_LEFT); // collapse, then the next folder
        key(g, MV_KEY_DOWN);
    }
    key(g, MV_KEY_HOME);

    // Splitter.
    mv_widget_focus(g.splitter);
    for (int i = 0; i < 20; ++i) {
        key(g, i < 10 ? MV_KEY_RIGHT : MV_KEY_LEFT);
    }
    key(g, MV_KEY_ENTER);
    key(g, MV_KEY_ENTER);

    // Controls page.
    mv_widget_set_value(g.tabs, 0.0);
    mv_ui_window_update(g.win);
    hover(g, g.port); // tooltip (shown at once on keyboard focus)
    mv_widget_focus(g.port);
    mv_ui_window_update(g.win);
    for (int i = 0; i < 20; ++i) {
        key(g, i < 10 ? MV_KEY_UP : MV_KEY_DOWN);
    }
    type(g, "9090");
    key(g, MV_KEY_ENTER);
    key(g, MV_KEY_ESCAPE);
    for (int i = 0; i < 10; ++i) {
        mv_widget_focus(g.upload);
        key(g, MV_KEY_SPACE);
    }
    mv_widget_focus(g.date);
    key(g, MV_KEY_DOWN, MV_MOD_ALT);
    for (int i = 0; i < 24; ++i) {
        key(g, MV_KEY_PAGE_DOWN);
        key(g, MV_KEY_RIGHT);
    }
    key(g, MV_KEY_ENTER);
    mv_widget_focus(g.color);
    key(g, MV_KEY_F4);
    for (int i = 0; i < 24; ++i) {
        key(g, (i & 1) != 0 ? MV_KEY_DOWN : MV_KEY_RIGHT);
    }
    key(g, MV_KEY_ESCAPE);

    // Notes page: type, select, copy, paste, undo, redo.
    key(g, MV_KEY_TAB, MV_MOD_CTRL);
    mv_widget_focus(g.notes);
    key(g, MV_KEY_END, MV_MOD_CTRL);
    for (int i = 0; i < 20; ++i) {
        type(g, "The quick brown fox jumps over the lazy dog. ");
        key(g, MV_KEY_ENTER);
    }
    key(g, MV_KEY_A, MV_MOD_CTRL);
    key(g, MV_KEY_C, MV_MOD_CTRL);
    key(g, MV_KEY_END, MV_MOD_CTRL);
    key(g, MV_KEY_V, MV_MOD_CTRL);
    for (int i = 0; i < 30; ++i) {
        key(g, MV_KEY_PAGE_UP);
    }
    for (int i = 0; i < 25; ++i) {
        key(g, MV_KEY_Z, MV_MOD_CTRL);
    }
    for (int i = 0; i < 5; ++i) {
        key(g, MV_KEY_Y, MV_MOD_CTRL);
    }

    // Data page: page the 100,000-row table, jump, move between cells.
    key(g, MV_KEY_TAB, MV_MOD_CTRL);
    mv_widget_focus(g.table);
    for (int i = 0; i < 200; ++i) {
        key(g, MV_KEY_PAGE_DOWN);
    }
    unsigned seed = 12345U;
    for (int i = 0; i < 200; ++i) {
        seed = seed * 1103515245U + 12345U;
        mv_table_scroll_to(g.table, (seed >> 8U) % g.opt.rows);
        mv_ui_window_update(g.win);
    }
    key(g, MV_KEY_END, MV_MOD_CTRL);
    for (int i = 0; i < 4; ++i) {
        key(g, MV_KEY_RIGHT);
    }
    key(g, MV_KEY_HOME, MV_MOD_CTRL);

    // Back to the first page, focus on the tree, everything closed.
    key(g, MV_KEY_TAB, MV_MOD_CTRL);
    mv_widget_focus(g.tree);
    mv_ui_window_update(g.win);
}

// MIYOV_STARTUP_TRACE=1: the framework lists its start-up steps on stderr
// at the first frame; --startup adds the moment the process exits.
bool startup_trace_on() {
    std::string env;
#if defined(_MSC_VER)
    char *value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, "MIYOV_STARTUP_TRACE") == 0 && value != nullptr) {
        env = value;
    }
    std::free(value);
#else
    if (const char *value = std::getenv("MIYOV_STARTUP_TRACE")) {
        env = value;
    }
#endif
    return !env.empty() && env != "0";
}

void poll(mv_app *app, void *) {
    Gallery &g = *g_gallery;
    const uint64_t frames = frames_presented(g);
    if (frames == 0) {
        return;
    }
    if (g.opt.startup) {
        if (startup_trace_on()) {
            std::fprintf(stderr, "  %8.1f           exit (--startup)\n", mv_process_uptime_ms());
            std::fflush(stderr);
        }
        std::fflush(stdout);
        std::_Exit(0); // the benchmark times process start to here
    }
    if (g.opt.frames >= 0) {
        if (frames >= static_cast<uint64_t>(g.opt.frames)) {
            mv_app_quit(app, 0);
        } else {
            key(g, MV_KEY_TAB); // nothing animates: move focus to present the next frame
        }
    }
}

void measure_step(mv_app *app, void *) {
    Gallery &g = *g_gallery;
    const bool load = g.opt.measure_load > 0.0;
    if (g.phase == 0) {
        if (load) {
            exercise(g);
        }
        // Settle (trims run 1 s after the last frame, the GPU release
        // after MIYOV_GPU_IDLE_RELEASE_SECONDS), then measure.
        g.phase = 1;
        mv_app_add_timer(app, static_cast<uint32_t>(settle_seconds() * 1000.0), 0, measure_step, nullptr,
                         nullptr);
        return;
    }
    if (g.phase == 1) {
        g.phase = 2;
        begin_measure(g);
        const double secs = load ? g.opt.measure_load : g.opt.measure_idle;
        mv_app_add_timer(app, static_cast<uint32_t>(secs * 1000.0), 0, measure_step, nullptr, nullptr);
        return;
    }
    if (input_during_measure(g) && ++g.attempts < 3) {
        // Not idle: someone used the mouse or keyboard on the window. Settle
        // and measure again (at most 3 times).
        std::printf("%s: mouse or keyboard input reached the window during the measurement; measuring again\n",
                    load ? "load" : "idle");
        g.phase = 1;
        mv_app_add_timer(app, static_cast<uint32_t>(settle_seconds() * 1000.0), 0, measure_step, nullptr, nullptr);
        return;
    }
    const bool ok = load ? end_measure(g, kLoadMemoryBudgetMb, "load") : end_measure(g, kIdleMemoryBudgetMb, "idle");
    if (g.only_woken && ++g.attempts < mv_probe::kIdleMeasurements) {
        std::printf("%s: too many wakeups and nothing else; measuring again\n", load ? "load" : "idle");
        std::fflush(stdout);
        g.phase = 1;
        mv_app_add_timer(app, static_cast<uint32_t>(settle_seconds() * 1000.0), 0, measure_step, nullptr, nullptr);
        return;
    }
    mv_app_quit(app, ok ? 0 : 3);
}

bool parse(int argc, char **argv, Options &o) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool has_next = i + 1 < argc;
        if (a == "--frames" && has_next) {
            o.frames = std::strtol(argv[++i], nullptr, 10);
        } else if (a == "--startup") {
            o.startup = true;
        } else if (a == "--rows" && has_next) {
            o.rows = static_cast<size_t>(std::strtoull(argv[++i], nullptr, 10));
        } else if (a == "--measure-idle" && has_next) {
            o.measure_idle = std::strtod(argv[++i], nullptr);
        } else if (a == "--measure-load" && has_next) {
            o.measure_load = std::strtod(argv[++i], nullptr);
        } else if (a == "--chrome" && has_next) {
            const std::string c = argv[++i];
            o.chrome = c == "macos"   ? MV_CHROME_MACOS
                       : c == "win11" ? MV_CHROME_WIN11
                       : c == "linux" ? MV_CHROME_LINUX
                                      : MV_CHROME_NATIVE;
        } else {
            std::fprintf(stderr, "usage: widget_pack_gallery [--frames N] [--startup] [--rows N] "
                                 "[--measure-idle S] [--measure-load S] [--chrome macos|win11|linux|native]\n");
            return false;
        }
    }
    if (o.rows == 0) {
        o.rows = 1;
    }
    return true;
}

} // namespace

int main(int argc, char **argv) {
    Gallery g;
    if (!parse(argc, argv, g.opt)) {
        return 2;
    }
    g_gallery = &g;

    mv_app_desc ad{};
    ad.struct_size = sizeof(ad);
    ad.name = kTitle;
#if defined(_WIN32)
    ad.chrome = MV_CHROME_WIN11;
#elif defined(__APPLE__)
    ad.chrome = MV_CHROME_MACOS;
#else
    ad.chrome = MV_CHROME_LINUX;
#endif
    if (mv_app_create(&ad, &g.app) != MV_OK) {
        std::fprintf(stderr, "widget_pack_gallery: mv_app_create failed\n");
        return 1;
    }
    mv_ui_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.title = kTitle;
    wd.width = 960;
    wd.height = 680;
    wd.flags = MV_WINDOW_RESIZABLE;
    wd.chrome = g.opt.chrome;
    if (mv_ui_window_create(g.app, &wd, &g.win) != MV_OK) {
        std::fprintf(stderr, "widget_pack_gallery: cannot create the window\n");
        mv_app_destroy(g.app);
        return 1;
    }
    build(g);

    if (g.opt.startup || g.opt.frames >= 0) {
        mv_app_add_timer(g.app, 1, 1, poll, nullptr, nullptr);
    }
    if (g.opt.measure_idle > 0.0 || g.opt.measure_load > 0.0) {
        mv_app_add_timer(g.app, 300, 0, measure_step, nullptr, nullptr);
    }
    const int32_t code = mv_app_run(g.app);
    mv_app_destroy(g.app);
    return code;
}
