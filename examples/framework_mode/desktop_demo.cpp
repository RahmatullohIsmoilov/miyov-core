// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Phase 5 desktop integration in Framework mode (Layer 2), all at once:
//
//   - several top-level windows: the main window and an owned "Notes"
//     window (stays above it, no taskbar button of its own);
//   - a pop-out: the Inspector panel moves into its own window and back
//     (its close button docks it too);
//   - drag and drop: fruit buttons drag text into the Basket, the Notes
//     window or another app; files and text dropped from the file manager
//     or another app land in the Basket; Ctrl+Shift+D on a fruit, then Tab
//     and Enter, is the keyboard alternative;
//   - native dialogs: Open, Save as, Choose folder and a message box (the
//     built-in MiyovUI dialogs where Linux has no portal, kdialog or zenity);
//   - a system tray icon with a menu, and an OS notification.
//
// Usage: desktop_demo [--frames N] [--measure-idle S] [--exercise]
//   --frames N         quit after N presented frames of the main window
//   --measure-idle S   with the Inspector popped out (three windows) and the
//                      tray icon created, settle, then idle S seconds and
//                      check the idle budgets: private memory < 20 MB, ~0%
//                      CPU, <= 1 wakeup/s across all threads. Exit 3 if over.
//   --exercise         with --measure-idle: first drag a fruit into the
//                      Basket and into Notes with the keyboard, pop the
//                      Inspector out, dock it and pop it out again.
//   --require-tray     with --measure-idle: fail unless a tray host shows the
//                      icon (CI runs it with fake desktop services on a
//                      private session bus)
//   --no-tray          skip the tray icon (it stays optional anyway: with no
//                      tray host the demo still runs, and says so)

#include <miyov/miyov.h>

#include "../common/process_probe.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

constexpr double kIdleMemoryBudgetMb = 20.0;
constexpr double kIdleCpuBudget = 0.005; // fraction of one core
constexpr double kWakeupsPerSecond = 1.0;

constexpr uint32_t kTrayShow = 1;
constexpr uint32_t kTrayNotify = 2;
constexpr uint32_t kTraySeparator = 3;
constexpr uint32_t kTrayQuit = 4;

struct Options {
    long frames = -1;
    double measure_idle = 0.0;
    bool exercise = false;
    bool tray = true;
    bool require_tray = false;
};

struct Demo {
    Options opt;
    mv_app *app = nullptr;
    mv_ui_window *main = nullptr;
    mv_ui_window *notes = nullptr;
    mv_widget *status = nullptr;
    mv_widget *inspector = nullptr;
    mv_widget *inspector_text = nullptr;
    mv_widget *basket = nullptr;
    mv_widget *notes_zone = nullptr;
    std::vector<mv_widget *> fruits;
    mv_tray *tray = nullptr;
    std::vector<uint8_t> icon;
    int drops = 0;
    int drops_at_drag_start = 0; // a fruit drag that adds none went to another app

    // --measure-idle
    int phase = 0;
    int attempts = 0;
    double cpu0 = 0.0;
    mv_probe::WakeupSnapshot wake0;
    Clock::time_point t0{};
};

Demo *g_demo = nullptr;

mv_widget *create(mv_widget *parent, uint32_t kind, const char *text = nullptr) {
    mv_widget *w = nullptr;
    if (mv_widget_create(parent, kind, &w) != MV_OK) {
        std::fprintf(stderr, "desktop_demo: mv_widget_create failed\n");
        std::exit(1);
    }
    if (text != nullptr) {
        mv_widget_set_text(w, text);
    }
    return w;
}

void set_status(Demo &d, const std::string &text) {
    mv_widget_set_text(d.status, text.c_str());
}

// ---- tray and notifications ---------------------------------------------------

// A 32x32 icon: a rounded accent square with a lighter diagonal.
void make_icon(Demo &d) {
    constexpr int n = 32;
    d.icon.assign(static_cast<size_t>(n) * n * 4, 0);
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            const int cx = std::min(x, n - 1 - x);
            const int cy = std::min(y, n - 1 - y);
            const bool corner = cx < 4 && cy < 4 && (4 - cx) * (4 - cx) + (4 - cy) * (4 - cy) > 16;
            uint8_t *p = &d.icon[(static_cast<size_t>(y) * n + static_cast<size_t>(x)) * 4];
            if (corner) {
                continue;
            }
            const bool stripe = std::abs(x - y) < 4;
            p[0] = stripe ? 0xA0 : 0x20;
            p[1] = stripe ? 0xD8 : 0x78;
            p[2] = 0xF0;
            p[3] = 0xFF;
        }
    }
}

mv_icon_image icon_image(const Demo &d) {
    mv_icon_image img{};
    img.width = 32;
    img.height = 32;
    img.stride = 32 * 4;
    img.pixels = d.icon.data();
    return img;
}

void on_notification(const mv_notification_event *e, void *userdata) {
    auto *d = static_cast<Demo *>(userdata);
    switch (e->type) {
    case MV_NOTIFICATION_EVENT_ACTIVATED:
        set_status(*d, "Notification clicked");
        break;
    case MV_NOTIFICATION_EVENT_ACTION:
        set_status(*d, e->action_index == 0 ? "Notification: Open basket" : "Notification: Dismiss");
        break;
    case MV_NOTIFICATION_EVENT_FAILED:
        set_status(*d, "This desktop shows no notifications");
        break;
    default:
        break;
    }
}

void notify(Demo &d) {
    static const char *const actions[] = {"Open basket", "Dismiss"};
    mv_notification_desc nd{};
    nd.struct_size = sizeof(nd);
    nd.title = "MiyovUI desktop demo";
    char body[96];
    std::snprintf(body, sizeof(body), "%d item%s in the basket.", d.drops, d.drops == 1 ? "" : "s");
    nd.body = body;
    nd.icon = icon_image(d);
    nd.actions = actions;
    nd.action_count = 2;
    nd.urgency = MV_NOTIFICATION_NORMAL;
    nd.callback = on_notification;
    nd.userdata = &d;
    if (mv_notification_show(&nd, nullptr) != MV_OK) {
        set_status(d, "Could not show a notification");
    }
}

void on_tray(const mv_tray_event *e, void *userdata) {
    auto *d = static_cast<Demo *>(userdata);
    switch (e->type) {
    case MV_TRAY_EVENT_ACTIVATE:
    case MV_TRAY_EVENT_SECONDARY:
        set_status(*d, "Tray icon clicked");
        mv_ui_window_show(d->main);
        break;
    case MV_TRAY_EVENT_MENU_ITEM:
        if (e->item_id == kTrayShow) {
            mv_ui_window_show(d->main);
            mv_ui_window_show(d->notes);
        } else if (e->item_id == kTrayNotify) {
            notify(*d);
        } else if (e->item_id == kTrayQuit) {
            mv_app_quit(d->app, 0);
        }
        break;
    case MV_TRAY_EVENT_STATUS: {
        const uint32_t s = mv_tray_get_status(e->tray);
        set_status(*d, s == MV_TRAY_STATUS_VISIBLE       ? "Tray icon shown"
                       : s == MV_TRAY_STATUS_UNAVAILABLE ? "No tray host on this desktop (the icon waits for one)"
                                                         : "Tray icon registering");
        break;
    }
    default:
        break;
    }
}

void create_tray(Demo &d) {
    mv_tray_desc td{};
    td.struct_size = sizeof(td);
    td.tooltip = "MiyovUI desktop demo";
    td.icon = icon_image(d);
    td.callback = on_tray;
    td.userdata = &d;
    if (mv_tray_create(&td, &d.tray) != MV_OK) {
        d.tray = nullptr;
        set_status(d, "No system tray here (no session bus)");
        return;
    }
    const mv_tray_menu_item items[] = {
        {kTrayShow, 0, "&Show windows", 0},
        {kTrayNotify, 0, "Send a &notification", 0},
        {kTraySeparator, 0, nullptr, MV_TRAY_ITEM_SEPARATOR},
        {kTrayQuit, 0, "&Quit", 0},
    };
    mv_tray_set_menu(d.tray, items, static_cast<uint32_t>(sizeof(items) / sizeof(items[0])));
}

// ---- dialogs -------------------------------------------------------------------

void on_file_dialog(const mv_dialog_result *r, void *userdata) {
    auto *d = static_cast<Demo *>(userdata);
    std::string s;
    if (r->status == MV_OK) {
        s = r->path_count == 1 ? "Chose " : "Chose " + std::to_string(r->path_count) + " files: ";
        for (uint32_t i = 0; i < r->path_count && i < 3; ++i) {
            s += (i > 0 ? ", " : "") + std::string(r->paths[i]);
        }
    } else if (r->status == MV_ERROR_CANCELLED) {
        s = "Cancelled";
    } else {
        s = "No file dialog here";
    }
    set_status(*d, s + " (" + r->backend + ")");
}

void file_dialog(Demo &d, uint32_t kind) {
    static const mv_file_filter filters[] = {{"Text files", "*.txt;*.md"}, {"All files", "*"}};
    mv_file_dialog_desc fd{};
    fd.struct_size = sizeof(fd);
    fd.kind = kind;
    fd.flags = kind == MV_FILE_DIALOG_OPEN ? static_cast<uint32_t>(MV_FILE_DIALOG_MULTIPLE) : 0U;
    fd.title = kind == MV_FILE_DIALOG_OPEN ? "Open files" : kind == MV_FILE_DIALOG_SAVE ? "Save basket" : "Choose a folder";
    fd.file_name = kind == MV_FILE_DIALOG_SAVE ? "basket.txt" : nullptr;
    if (kind != MV_FILE_DIALOG_FOLDER) {
        fd.filters = filters;
        fd.filter_count = 2;
    }
    if (mv_ui_file_dialog_show(d.app, d.main, &fd, on_file_dialog, &d) != MV_OK) {
        set_status(d, "Could not open the dialog");
    }
}

void on_message_box(const mv_dialog_result *r, void *userdata) {
    auto *d = static_cast<Demo *>(userdata);
    const char *answer = r->button == MV_MESSAGE_BUTTON_YES      ? "Yes"
                         : r->button == MV_MESSAGE_BUTTON_NO     ? "No"
                         : r->button == MV_MESSAGE_BUTTON_CANCEL ? "Cancel"
                                                                 : "nothing";
    set_status(*d, std::string("Answered ") + answer + " (" + r->backend + ")");
    if (r->button == MV_MESSAGE_BUTTON_YES) {
        for (size_t i = mv_widget_child_count(d->basket); i > 1; --i) {
            mv_widget_destroy(mv_widget_child_at(d->basket, i - 1));
        }
        d->drops = 0;
    }
}

void message_box(Demo &d) {
    mv_message_box_desc md{};
    md.struct_size = sizeof(md);
    md.title = "Empty the basket?";
    md.message = "Empty the basket?";
    md.detail = "The fruit dropped into it are removed.";
    md.icon = MV_MESSAGE_QUESTION;
    md.buttons = MV_MESSAGE_BUTTONS_YES_NO_CANCEL;
    md.default_button = MV_MESSAGE_BUTTON_NO;
    if (mv_ui_message_box_show(d.app, d.main, &md, on_message_box, &d) != MV_OK) {
        set_status(d, "Could not open the message box");
    }
}

// ---- drag and drop ------------------------------------------------------------------

bool provide_fruit(mv_widget *source, mv_drag_data *data, uint32_t *actions, void *userdata) {
    static_cast<Demo *>(userdata)->drops_at_drag_start = static_cast<Demo *>(userdata)->drops;
    // The strings are copied right after this call.
    static thread_local char text[64];
    mv_widget_get_text(source, text, sizeof(text));
    data->text = text;
    data->text_length = SIZE_MAX;
    *actions = MV_DRAG_ACTION_COPY;
    return true;
}

void fruit_finished(mv_widget *source, uint32_t action, void *userdata) {
    auto *d = static_cast<Demo *>(userdata);
    if (action == MV_DRAG_ACTION_NONE) {
        set_status(*d, "Drag cancelled");
    } else if (d->drops == d->drops_at_drag_start) {
        char text[64];
        mv_widget_get_text(source, text, sizeof(text));
        set_status(*d, std::string("Copied ") + text + " to another app");
    }
}

uint32_t on_drop(mv_widget *target, const mv_drop_event *e, void *userdata) {
    auto *d = static_cast<Demo *>(userdata);
    if (e->type != MV_EVENT_DROP) {
        // ENTER / OVER: accept with a copy; the target is outlined meanwhile.
        return (e->actions & MV_DRAG_ACTION_COPY) != 0U ? static_cast<uint32_t>(MV_DRAG_ACTION_COPY) : 0U;
    }
    std::string what;
    if (e->text != nullptr) {
        what = e->text;
    }
    for (uint32_t i = 0; i < e->file_count; ++i) {
        what += (what.empty() ? "" : ", ") + std::string(e->files[i]);
    }
    mv_widget *item = create(target, MV_WIDGET_LABEL, what.c_str());
    (void)item;
    ++d->drops;
    const char *where = target == d->basket ? "Basket" : "Notes";
    set_status(*d, std::string("Dropped into ") + where + (e->from_keyboard ? " with the keyboard" : "") +
                       (e->from_self ? "" : " from another app") + ": " + what);
    return MV_DRAG_ACTION_COPY;
}

// ---- pop-out -------------------------------------------------------------------------

void on_dock(mv_widget *widget, uint32_t, void *userdata) {
    auto *d = static_cast<Demo *>(userdata);
    const bool out = mv_widget_popout_window(widget) != nullptr;
    set_status(*d, out ? "Inspector popped out" : "Inspector docked");
}

void toggle_inspector(Demo &d) {
    if (mv_widget_popout_window(d.inspector) != nullptr) {
        mv_widget_dock(d.inspector);
        return;
    }
    mv_ui_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.title = "Inspector";
    wd.width = 320;
    wd.height = 220;
    wd.flags = MV_WINDOW_RESIZABLE;
    wd.chrome = MV_CHROME_APP_DEFAULT;
    if (mv_widget_pop_out(d.inspector, &wd, nullptr) != MV_OK) {
        set_status(d, "Could not pop the Inspector out");
    }
}

// ---- buttons -------------------------------------------------------------------------------

enum Action : uintptr_t { kOpen, kSave, kFolder, kMessage, kNotify, kPopOut };

struct ButtonCtx {
    Demo *demo;
    Action action;
};

std::vector<ButtonCtx> g_buttons; // reserved up front: pointers stay valid

void on_button(mv_widget *, uint32_t, void *userdata) {
    auto *b = static_cast<ButtonCtx *>(userdata);
    Demo &d = *b->demo;
    switch (b->action) {
    case kOpen:
        file_dialog(d, MV_FILE_DIALOG_OPEN);
        break;
    case kSave:
        file_dialog(d, MV_FILE_DIALOG_SAVE);
        break;
    case kFolder:
        file_dialog(d, MV_FILE_DIALOG_FOLDER);
        break;
    case kMessage:
        message_box(d);
        break;
    case kNotify:
        notify(d);
        break;
    case kPopOut:
        toggle_inspector(d);
        break;
    }
}

void add_button(Demo &d, mv_widget *row, const char *text, Action action) {
    mv_widget *b = create(row, MV_WIDGET_BUTTON, text);
    g_buttons.push_back(ButtonCtx{&d, action});
    mv_widget_connect(b, MV_WIDGET_EVENT_ACTIVATE, on_button, &g_buttons.back(), nullptr);
}

bool build(Demo &d) {
    g_buttons.reserve(8);
    mv_widget *root = mv_ui_window_root(d.main);
    create(root, MV_WIDGET_LABEL,
           "Drag a fruit into the Basket, into Notes or into another app; drop files or text from other apps "
           "into the Basket. Keyboard: focus a fruit, Ctrl+Shift+D, then Tab to a target and Enter.");
    mv_widget *row = create(root, MV_WIDGET_ROW);
    add_button(d, row, "Open...", kOpen);
    add_button(d, row, "Save as...", kSave);
    add_button(d, row, "Choose folder...", kFolder);
    add_button(d, row, "Empty basket...", kMessage);
    add_button(d, row, "Notify", kNotify);
    add_button(d, row, "Pop out / dock Inspector", kPopOut);

    mv_widget *body = create(root, MV_WIDGET_ROW);
    mv_widget *fruit_col = create(body, MV_WIDGET_COLUMN);
    mv_widget_set_accessible_label(fruit_col, "Fruit");
    create(fruit_col, MV_WIDGET_LABEL, "Fruit");
    mv_drag_source_desc sd{};
    sd.struct_size = sizeof(sd);
    sd.provide = provide_fruit;
    sd.finished = fruit_finished;
    sd.userdata = &d;
    for (const char *name : {"Apple", "Banana", "Cherry"}) {
        mv_widget *f = create(fruit_col, MV_WIDGET_BUTTON, name);
        mv_widget_set_drag_source(f, &sd);
        d.fruits.push_back(f);
    }

    d.basket = create(body, MV_WIDGET_COLUMN);
    mv_widget_set_accessible_label(d.basket, "Basket");
    mv_widget_set_size(d.basket, 260.0f, 0.0f);
    create(d.basket, MV_WIDGET_LABEL, "Basket (drop here)");
    mv_widget_set_drop_target(d.basket, MV_DRAG_FORMAT_TEXT | MV_DRAG_FORMAT_FILES, on_drop, &d);

    d.inspector = create(body, MV_WIDGET_COLUMN);
    mv_widget_set_accessible_label(d.inspector, "Inspector");
    create(d.inspector, MV_WIDGET_LABEL, "Inspector");
    d.inspector_text = create(d.inspector, MV_WIDGET_LABEL, "Pop me out into my own window and back.");
    mv_widget_connect(d.inspector, MV_WIDGET_EVENT_DOCK, on_dock, &d, nullptr);

    d.status = create(root, MV_WIDGET_LABEL, "Ready");

    // The second top-level window, owned by the main one.
    mv_ui_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.title = "Notes";
    wd.width = 360;
    wd.height = 260;
    wd.flags = MV_WINDOW_RESIZABLE;
    wd.chrome = MV_CHROME_APP_DEFAULT;
    if (mv_ui_window_create(d.app, &wd, &d.notes) != MV_OK) {
        return false;
    }
    mv_ui_window_set_owner(d.notes, d.main);
    mv_widget *nroot = mv_ui_window_root(d.notes);
    d.notes_zone = create(nroot, MV_WIDGET_COLUMN);
    mv_widget_set_accessible_label(d.notes_zone, "Notes");
    create(d.notes_zone, MV_WIDGET_LABEL, "Notes (drop fruit here)");
    mv_widget_set_drop_target(d.notes_zone, MV_DRAG_FORMAT_TEXT, on_drop, &d);
    return true;
}

// ---- --frames, --exercise and --measure-idle ------------------------------------------------

void key(mv_ui_window *w, uint32_t keycode, uint32_t mods = 0) {
    mv_event e{};
    e.struct_size = sizeof(e);
    e.type = MV_EVENT_KEY;
    e.data.key.keycode = keycode;
    e.data.key.pressed = true;
    e.data.key.modifiers = mods;
    mv_ui_window_dispatch_event(w, &e);
    e.data.key.pressed = false;
    mv_ui_window_dispatch_event(w, &e);
}

void update_all(Demo &d) {
    for (size_t i = 0; i < mv_app_window_count(d.app); ++i) {
        mv_ui_window_update(mv_app_window_at(d.app, i));
    }
}

// Keyboard drags (the accessible alternative): Apple into the Basket,
// Banana into Notes (Tab moves to the next target that accepts, in every
// window); the Inspector out, docked and out again.
bool exercise(Demo &d) {
    const int before = d.drops;
    mv_widget_focus(d.fruits[0]);
    key(d.main, MV_KEY_D, MV_MOD_CTRL | MV_MOD_SHIFT);
    key(d.main, MV_KEY_ENTER); // the first target is the Basket
    update_all(d);
    mv_widget_focus(d.fruits[1]);
    key(d.main, MV_KEY_D, MV_MOD_CTRL | MV_MOD_SHIFT);
    key(d.main, MV_KEY_TAB); // on to Notes, in the other window
    key(d.main, MV_KEY_ENTER);
    update_all(d);
    toggle_inspector(d);
    update_all(d);
    toggle_inspector(d);
    update_all(d);
    toggle_inspector(d);
    update_all(d);
    const bool ok = d.drops == before + 2 && mv_widget_popout_window(d.inspector) != nullptr && !mv_app_drag_active(d.app);
    std::printf("exercise: %d keyboard drops, Inspector %s: %s\n", d.drops - before,
                mv_widget_popout_window(d.inspector) != nullptr ? "popped out" : "docked", ok ? "ok" : "FAILED");
    return ok;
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

// Wakeups between two snapshots: Linux counts the process total, Windows
// adds up each live thread's own increase.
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

const char *tray_state(const Demo &d) {
    if (d.tray == nullptr) {
        return "none (no session bus)";
    }
    switch (mv_tray_get_status(d.tray)) {
    case MV_TRAY_STATUS_VISIBLE:
        return "visible";
    case MV_TRAY_STATUS_UNAVAILABLE:
        return "created, no tray host";
    default:
        return "registering";
    }
}

void measure_step(mv_app *app, void *) {
    Demo &d = *g_demo;
    if (d.phase == 0) {
        if (d.opt.exercise && !exercise(d)) {
            mv_app_quit(app, 4);
            return;
        }
        if (mv_widget_popout_window(d.inspector) == nullptr) {
            toggle_inspector(d); // three windows open while idle
        }
        d.phase = 1;
        mv_app_add_timer(app, static_cast<uint32_t>(settle_seconds() * 1000.0), 0, measure_step, nullptr, nullptr);
        return;
    }
    if (d.phase == 1) {
        d.phase = 2;
        d.cpu0 = mv_probe::process_cpu_seconds();
        d.wake0 = mv_probe::wakeup_snapshot(false);
        d.t0 = Clock::now();
        mv_app_add_timer(app, static_cast<uint32_t>(d.opt.measure_idle * 1000.0), 0, measure_step, nullptr,
                         nullptr);
        return;
    }
    const double secs = std::chrono::duration<double>(Clock::now() - d.t0).count();
    const double cpu = (mv_probe::process_cpu_seconds() - d.cpu0) / secs;
    const mv_probe::WakeupSnapshot wake1 = mv_probe::wakeup_snapshot(true);
    // The timer wakeup that ends this measurement is ours.
    const double wakes = std::max(0.0, wakeups_between(d.wake0, wake1) - 1.0);
    double shared = 0.0;
    const double mem = mv_probe::resident_mb(&shared);
    const double per_s = wakes / secs;
    std::printf("idle with %zu windows open, tray icon %s, %u tray icon%s: %.1f s, CPU %.2f%%, wakeups %.2f/s, "
                "private memory %.1f MB (budget %.0f MB), shared %.1f MB\n",
                mv_app_window_count(app), tray_state(d), mv_tray_count(), mv_tray_count() == 1 ? "" : "s", secs,
                cpu * 100.0, per_s, mem, kIdleMemoryBudgetMb, shared);
    const bool tray_ok = !d.opt.require_tray ||
                         (d.tray != nullptr && mv_tray_get_status(d.tray) == MV_TRAY_STATUS_VISIBLE);
    const bool ok = tray_ok && mv_app_window_count(app) >= 3 && mem >= 0.0 && mem < kIdleMemoryBudgetMb &&
                    cpu <= kIdleCpuBudget && per_s <= kWakeupsPerSecond;
    if (!ok) {
        std::printf("  memory read from the disk %llu times\n",
                    static_cast<unsigned long long>(wake1.page_reads - d.wake0.page_reads));
        for (const auto &t : wake1.threads) {
            uint64_t before = 0;
            for (const auto &b : d.wake0.threads) {
                if (b.id == t.id) {
                    before = b.switches;
                }
            }
            std::printf("  thread %lu %-20s wakeups %llu\n", t.id, t.name.c_str(),
                        static_cast<unsigned long long>(t.switches >= before ? t.switches - before : 0U));
        }
    }
    const bool only_woken = tray_ok && mv_app_window_count(app) >= 3 && mem >= 0.0 && mem < kIdleMemoryBudgetMb &&
                            cpu <= kIdleCpuBudget && per_s > kWakeupsPerSecond;
    if (only_woken && ++d.attempts < mv_probe::kIdleMeasurements) {
        std::printf("idle: too many wakeups and nothing else; measuring again\n");
        std::fflush(stdout);
        d.phase = 1;
        mv_app_add_timer(app, static_cast<uint32_t>(settle_seconds() * 1000.0), 0, measure_step, nullptr, nullptr);
        return;
    }
    std::printf("%s\n", ok ? "PASS" : "FAIL: over budget");
    std::fflush(stdout);
    mv_app_quit(app, ok ? 0 : 3);
}

void frames_tick(mv_app *app, void *) {
    Demo &d = *g_demo;
    mv_ui_frame_stats st{};
    st.struct_size = sizeof(st);
    mv_ui_window_get_frame_stats(d.main, &st);
    if (st.frames >= static_cast<uint64_t>(d.opt.frames)) {
        mv_app_quit(app, 0);
        return;
    }
    mv_widget_invalidate(mv_ui_window_root(d.main));
}

bool parse(int argc, char **argv, Options &o) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool has_next = i + 1 < argc;
        if (a == "--frames" && has_next) {
            o.frames = std::strtol(argv[++i], nullptr, 10);
        } else if (a == "--measure-idle" && has_next) {
            o.measure_idle = std::strtod(argv[++i], nullptr);
        } else if (a == "--exercise") {
            o.exercise = true;
        } else if (a == "--require-tray") {
            o.require_tray = true;
        } else if (a == "--no-tray") {
            o.tray = false;
        } else {
            std::fprintf(stderr, "usage: desktop_demo [--frames N] [--measure-idle S] [--exercise] [--require-tray] [--no-tray]\n");
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char **argv) {
    Demo d;
    if (!parse(argc, argv, d.opt)) {
        return 2;
    }
    g_demo = &d;
    make_icon(d);
    mv_desktop_set_app_info("dev.miyovui.DesktopDemo", "MiyovUI desktop demo");

    mv_app_desc ad{};
    ad.struct_size = sizeof(ad);
    ad.name = "MiyovUI desktop demo";
#if defined(_WIN32)
    ad.chrome = MV_CHROME_WIN11;
#else
    ad.chrome = MV_CHROME_LINUX;
#endif
    if (mv_app_create(&ad, &d.app) != MV_OK) {
        std::fprintf(stderr, "desktop_demo: mv_app_create failed\n");
        return 1;
    }
    mv_ui_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.title = "MiyovUI desktop demo";
    wd.width = 900;
    wd.height = 520;
    wd.flags = MV_WINDOW_RESIZABLE;
    wd.chrome = MV_CHROME_APP_DEFAULT;
    if (mv_ui_window_create(d.app, &wd, &d.main) != MV_OK || !build(d)) {
        std::fprintf(stderr, "desktop_demo: cannot create the windows\n");
        mv_app_destroy(d.app);
        return 1;
    }
    if (d.opt.tray) {
        create_tray(d);
    }
    // The tray icon keeps the app running with every window closed; its
    // Quit item ends it. Tests quit on their own.
    if (d.opt.frames >= 0) {
        mv_app_add_timer(d.app, 10, 10, frames_tick, nullptr, nullptr);
    }
    if (d.opt.measure_idle > 0.0) {
        mv_app_add_timer(d.app, 300, 0, measure_step, nullptr, nullptr);
    }
    const int32_t code = mv_app_run(d.app);
    if (d.tray != nullptr) {
        mv_tray_destroy(d.tray);
    }
    mv_app_destroy(d.app);
    return code;
}
