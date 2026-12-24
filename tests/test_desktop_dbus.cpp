// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Phase 5, Linux: the D-Bus and helper-process paths of miyov/desktop.h end
// to end, on a private session bus (run under `dbus-run-session --`).
//
//   1. The bus has no desktop services: a tray icon reports UNAVAILABLE, a
//      notification FAILED, and with no helper on PATH every dialog reports
//      MV_ERROR_UNSUPPORTED (the portal is missing too).
//   2. A fake `zenity` on PATH answers file dialogs and message boxes
//      (the GTK-free fallback, driven through its command line).
//   3. tests/tools/mock_desktop starts the portal, the StatusNotifierWatcher
//      (acting as tray host) and the notification server: the waiting tray
//      icon turns VISIBLE, the host's Activate and menu click arrive, and
//      notifications, portal file dialogs and cancellations come back.
//
// Exits 77 (skipped) when there is no session bus.

#include "mv_test.hpp"

#include "dbus.hpp" // miyov-window's D-Bus client, to tell the mock what to change

#include <miyov/desktop.h>
#include <miyov/testing.h>
#include <miyov/window.h>

#include <atomic>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#ifndef MIYOV_MOCK_DESKTOP
#error "MIYOV_MOCK_DESKTOP must name the mock_desktop executable"
#endif

namespace {

struct DialogResult {
    bool called = false;
    mv_result status = MV_OK;
    std::string backend;
    std::vector<std::string> paths;
    uint32_t filter_index = 0;
    uint32_t button = 0;
};

void on_dialog(const mv_dialog_result *r, void *userdata) {
    auto *out = static_cast<DialogResult *>(userdata);
    out->called = true;
    out->status = r->status;
    out->backend = r->backend != nullptr ? r->backend : "";
    out->paths.clear();
    for (uint32_t i = 0; i < r->path_count; ++i) {
        out->paths.emplace_back(r->paths[i]);
    }
    out->filter_index = r->filter_index;
    out->button = r->button;
}

struct TrayLog {
    std::vector<mv_tray_event> events;
};

void on_tray(const mv_tray_event *ev, void *userdata) {
    static_cast<TrayLog *>(userdata)->events.push_back(*ev);
}

size_t tray_count(const TrayLog &log, uint32_t type) {
    size_t n = 0;
    for (const mv_tray_event &e : log.events) {
        n += e.type == type ? 1U : 0U;
    }
    return n;
}

struct NotificationLog {
    std::vector<mv_notification_event> events;
};

void on_notification(const mv_notification_event *ev, void *userdata) {
    static_cast<NotificationLog *>(userdata)->events.push_back(*ev);
}

// Pump the loop until `done()` or about 5 s.
template <typename F> bool pump_until(F done) {
    for (int i = 0; i < 500; ++i) {
        if (done()) {
            return true;
        }
        mv_wait_events(10);
    }
    return done();
}

DialogResult run_file_dialog(const mv_file_dialog_desc &d) {
    DialogResult r;
    MV_CHECK_EQ(mv_file_dialog_show(&d, on_dialog, &r), MV_OK);
    MV_CHECK(!r.called);
    MV_CHECK(pump_until([&] { return r.called; }));
    return r;
}

DialogResult run_message_box(const mv_message_box_desc &d) {
    DialogResult r;
    MV_CHECK_EQ(mv_message_box_show(&d, on_dialog, &r), MV_OK);
    MV_CHECK(pump_until([&] { return r.called; }));
    return r;
}

mv_file_dialog_desc file_desc(uint32_t kind, const char *title) {
    mv_file_dialog_desc d{};
    d.struct_size = sizeof(d);
    d.kind = kind;
    d.title = title;
    return d;
}

mv_message_box_desc message_desc(uint32_t buttons, const char *message) {
    mv_message_box_desc d{};
    d.struct_size = sizeof(d);
    d.title = "Question";
    d.message = message;
    d.buttons = buttons;
    return d;
}

uint8_t g_icon[16 * 16 * 4];

const mv_tray_menu_item kMenu[] = {
    {1, 0, "&Open", 0},
    {2, 0, nullptr, MV_TRAY_ITEM_SEPARATOR},
    {3, 0, "Mock Click", 0},
    {4, 0, "More", 0},
    {5, 4, "Disabled", MV_TRAY_ITEM_DISABLED},
    {6, 4, "Checked", MV_TRAY_ITEM_CHECKABLE | MV_TRAY_ITEM_CHECKED},
};

mv_tray *make_tray(TrayLog *log, const char *tooltip) {
    for (size_t i = 0; i < sizeof(g_icon); i += 4) {
        g_icon[i] = 0x30;
        g_icon[i + 1] = 0x80;
        g_icon[i + 2] = 0xF0;
        g_icon[i + 3] = 0xFF;
    }
    mv_tray_desc td{};
    td.struct_size = sizeof(td);
    td.tooltip = tooltip;
    td.icon = mv_icon_image{16, 16, 16 * 4, g_icon};
    td.callback = on_tray;
    td.userdata = log;
    mv_tray *tray = nullptr;
    MV_CHECK_EQ(mv_tray_create(&td, &tray), MV_OK);
    MV_CHECK(tray != nullptr);
    if (tray != nullptr) {
        MV_CHECK_EQ(mv_tray_set_menu(tray, kMenu, sizeof(kMenu) / sizeof(kMenu[0])), MV_OK);
    }
    return tray;
}

uint32_t notify(NotificationLog *log, const char *title, const char *const *actions = nullptr,
                uint32_t action_count = 0) {
    mv_notification_desc nd{};
    nd.struct_size = sizeof(nd);
    nd.title = title;
    nd.body = "Body text";
    nd.icon = mv_icon_image{16, 16, 16 * 4, g_icon};
    nd.actions = actions;
    nd.action_count = action_count;
    nd.urgency = MV_NOTIFICATION_NORMAL;
    nd.callback = on_notification;
    nd.userdata = log;
    uint32_t id = 0;
    MV_CHECK_EQ(mv_notification_show(&nd, &id), MV_OK);
    MV_CHECK(id != 0);
    return id;
}

bool write_file(const std::string &path, const std::string &text, mode_t mode) {
    FILE *f = std::fopen(path.c_str(), "w");
    if (f == nullptr) {
        return false;
    }
    std::fputs(text.c_str(), f);
    std::fclose(f);
    return chmod(path.c_str(), mode) == 0;
}

std::string read_file(const std::string &path) {
    std::string out;
    FILE *f = std::fopen(path.c_str(), "r");
    if (f == nullptr) {
        return out;
    }
    char buf[512];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
        out.append(buf, n);
    }
    std::fclose(f);
    return out;
}

// The mock services, a child process with pipes on stdin and stdout.
struct Mock {
    pid_t pid = -1;
    int in = -1;  // its stdin: closing it ends the mock
    int out = -1; // its stdout
    std::string seen;

    bool start() {
        int to_child[2];
        int from_child[2];
        if (pipe(to_child) != 0 || pipe(from_child) != 0) {
            return false;
        }
        pid = fork();
        if (pid == 0) {
            dup2(to_child[0], STDIN_FILENO);
            dup2(from_child[1], STDOUT_FILENO);
            close(to_child[0]);
            close(to_child[1]);
            close(from_child[0]);
            close(from_child[1]);
            execl(MIYOV_MOCK_DESKTOP, MIYOV_MOCK_DESKTOP, static_cast<char *>(nullptr));
            _exit(127);
        }
        close(to_child[0]);
        close(from_child[1]);
        in = to_child[1];
        out = from_child[0];
        fcntl(out, F_SETFL, fcntl(out, F_GETFL) | O_NONBLOCK);
        return pid > 0;
    }

    // Read what the mock printed so far.
    void drain() {
        char buf[512];
        ssize_t n = 0;
        while ((n = read(out, buf, sizeof(buf))) > 0) {
            seen.append(buf, static_cast<size_t>(n));
        }
    }

    bool printed(const std::string &line) {
        drain();
        return seen.find(line + "\n") != std::string::npos;
    }

    bool wait_ready() {
        for (int i = 0; i < 500; ++i) {
            if (printed("ready")) {
                return true;
            }
            pollfd p{out, POLLIN, 0};
            poll(&p, 1, 10);
        }
        return false;
    }

    void stop() {
        if (in >= 0) {
            close(in);
            in = -1;
        }
        if (pid > 0) {
            int status = 0;
            for (int i = 0; i < 200; ++i) {
                if (waitpid(pid, &status, WNOHANG) == pid) {
                    pid = -1;
                    break;
                }
                usleep(10000);
            }
            if (pid > 0) {
                kill(pid, SIGKILL);
                waitpid(pid, &status, 0);
                pid = -1;
            }
        }
        if (out >= 0) {
            drain();
            close(out);
            out = -1;
        }
    }
};

// ---- 1. a bus without services ------------------------------------------------

void test_no_services(mv_tray **tray, TrayLog *tray_log, const std::string &empty_dir) {
    setenv("PATH", empty_dir.c_str(), 1);

    *tray = make_tray(tray_log, "Waiting tray");
    MV_CHECK(mv_tray_count() == 1U);
    MV_CHECK(pump_until([&] { return mv_tray_get_status(*tray) == MV_TRAY_STATUS_UNAVAILABLE; }));
    MV_CHECK(tray_count(*tray_log, MV_TRAY_EVENT_STATUS) >= 1U);
    // No host: simulated clicks still reach the item's real D-Bus object.
    MV_CHECK_EQ(mv_tray_simulate(*tray, MV_TRAY_EVENT_MENU_ITEM, 1), MV_OK);
    MV_CHECK(pump_until([&] { return tray_count(*tray_log, MV_TRAY_EVENT_MENU_ITEM) == 1U; }));
    MV_CHECK(!tray_log->events.empty() && tray_log->events.back().item_id == 1U);
    MV_CHECK_EQ(mv_tray_simulate(*tray, MV_TRAY_EVENT_MENU_ITEM, 5), MV_ERROR_INVALID_STATE); // disabled
    MV_CHECK_EQ(mv_tray_simulate(*tray, MV_TRAY_EVENT_MENU_ITEM, 99), MV_ERROR_NOT_FOUND);

    NotificationLog nlog;
    const uint32_t id = notify(&nlog, "nobody listens");
    MV_CHECK(pump_until([&] { return !nlog.events.empty(); }));
    MV_CHECK(!nlog.events.empty() && nlog.events[0].type == MV_NOTIFICATION_EVENT_FAILED && nlog.events[0].id == id);

    // No portal and no helper: unsupported, so Framework mode shows its own.
    DialogResult r = run_file_dialog(file_desc(MV_FILE_DIALOG_OPEN, "Open"));
    MV_CHECK_EQ(r.status, MV_ERROR_UNSUPPORTED);
    MV_CHECK_EQ(r.backend, std::string("none"));
    r = run_message_box(message_desc(MV_MESSAGE_BUTTONS_OK, "Hello"));
    MV_CHECK_EQ(r.status, MV_ERROR_UNSUPPORTED);
    MV_CHECK_EQ(mv_dialog_pending_count(), 0U);
}

// ---- 2. the zenity fallback ---------------------------------------------------------

void test_zenity(const std::string &dir) {
    const std::string log = dir + "/zenity.log";
    // Logs its arguments; answers like zenity would.
    const std::string script = "#!/bin/sh\n"
                               "printf '%s\\n' \"$@\" >> '" +
                               log +
                               "'\n"
                               "printf '%s\\n' '--' >> '" +
                               log +
                               "'\n"
                               "for a in \"$@\"; do\n"
                               "  case \"$a\" in\n"
                               "    --title=cancel) exit 1 ;;\n"
                               "    --multiple) printf '/tmp/one.txt\\n/tmp/two words.txt\\n'; exit 0 ;;\n"
                               "    --question) q=1 ;;\n"
                               "    --text=no) exit 1 ;;\n"
                               "    --text=extra) printf 'Cancel\\n'; exit 1 ;;\n"
                               "  esac\n"
                               "done\n"
                               "[ -n \"$q\" ] && exit 0\n"
                               "case \"$*\" in *--file-selection*) printf '/tmp/zenity-picked.txt\\n' ;; esac\n"
                               "exit 0\n";
    MV_CHECK(write_file(dir + "/zenity", script, 0755));
    setenv("MIYOV_DIALOG_BACKEND", "zenity", 1);

    mv_file_filter filters[] = {{"Text", "*.txt"}, {"Images", "*.png;*.jpg"}};
    mv_file_dialog_desc d = file_desc(MV_FILE_DIALOG_OPEN, "Pick");
    d.filters = filters;
    d.filter_count = 2;
    d.folder = "/tmp";
    DialogResult r = run_file_dialog(d);
    MV_CHECK_EQ(r.status, MV_OK);
    MV_CHECK_EQ(r.backend, std::string("zenity"));
    MV_CHECK(r.paths.size() == 1 && r.paths[0] == "/tmp/zenity-picked.txt");
    const std::string args = read_file(log);
    MV_CHECK(args.find("--file-selection\n") != std::string::npos);
    MV_CHECK(args.find("--title=Pick\n") != std::string::npos);
    MV_CHECK(args.find("--file-filter=Images | *.png *.jpg\n") != std::string::npos);

    d.flags = MV_FILE_DIALOG_MULTIPLE;
    r = run_file_dialog(d);
    MV_CHECK(r.status == MV_OK && r.paths.size() == 2);
    MV_CHECK(r.paths.size() == 2 && r.paths[1] == "/tmp/two words.txt");

    r = run_file_dialog(file_desc(MV_FILE_DIALOG_FOLDER, "cancel"));
    MV_CHECK_EQ(r.status, MV_ERROR_CANCELLED);
    MV_CHECK(r.paths.empty());

    r = run_message_box(message_desc(MV_MESSAGE_BUTTONS_YES_NO, "yes"));
    MV_CHECK(r.status == MV_OK && r.button == MV_MESSAGE_BUTTON_YES);
    r = run_message_box(message_desc(MV_MESSAGE_BUTTONS_YES_NO, "no"));
    MV_CHECK(r.status == MV_OK && r.button == MV_MESSAGE_BUTTON_NO);
    r = run_message_box(message_desc(MV_MESSAGE_BUTTONS_OK_CANCEL, "no"));
    MV_CHECK(r.status == MV_OK && r.button == MV_MESSAGE_BUTTON_CANCEL);
    r = run_message_box(message_desc(MV_MESSAGE_BUTTONS_YES_NO_CANCEL, "extra"));
    MV_CHECK(r.status == MV_OK && r.button == MV_MESSAGE_BUTTON_CANCEL);
    r = run_message_box(message_desc(MV_MESSAGE_BUTTONS_OK, "info"));
    MV_CHECK(r.status == MV_OK && r.button == MV_MESSAGE_BUTTON_OK);
    MV_CHECK(read_file(log).find("--text=info\n") != std::string::npos);
    unsetenv("MIYOV_DIALOG_BACKEND");
}

// ---- the desktop's accent color ----------------------------------------------------------

// Change a setting of the mock desktop (org.miyov.MockDesktop) and wait for
// its answer, which comes before the SettingChanged signal.
bool tell_mock(const char *method, const char *signature = "", std::string body = std::string()) {
    using namespace miyov::window::dbus;
    Bus *bus = Bus::session();
    if (bus == nullptr) {
        return false;
    }
    std::atomic<int> answer{0};
    bus->run([&answer, bus, method, signature, body] {
        Message m = Message::call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                  "org.miyov.MockDesktop", method);
        m.signature = signature;
        m.body = body;
        bus->call(std::move(m), [&answer](const Message &r) { answer.store(r.is_error() ? -1 : 1); }, 3000);
    });
    MV_CHECK(pump_until([&answer] { return answer.load() != 0; }));
    return answer.load() == 1;
}

bool set_gtk_theme(const char *name) {
    miyov::window::dbus::Writer w;
    w.str(name);
    return tell_mock("SetGtkTheme", "s", std::move(w.bytes()));
}

// Waits until the desktop's accent is `rgb` (-1: none).
bool accent_becomes(long rgb) {
    return pump_until([rgb] {
        mv_appearance a{};
        a.struct_size = sizeof(a);
        if (mv_desktop_get_appearance(&a) != MV_OK) {
            return false;
        }
        const auto byte = [](float v) { return std::lround(v * 255.0f); };
        return (a.has_accent ? (byte(a.accent.r) << 16) | (byte(a.accent.g) << 8) | byte(a.accent.b) : -1L) == rgb;
    });
}

void test_accent(pid_t mock_pid) {
    unsetenv("MIYOV_APPEARANCE"); // the mock's settings, not the machine's
    // Ubuntu 24.04: no accent-color in the portal, the color is in the name
    // of the GTK theme. The portal is slow to answer, as when it has just
    // been started: the first call does not wait for it, and the color
    // arrives as a change.
    MV_CHECK(set_gtk_theme("Yaru-blue-dark"));
    tell_mock("Nothing"); // answered after the signal of the change was sent
    kill(mock_pid, SIGSTOP);
    int status = 0; // it goes on running for a moment, and could still answer
    MV_CHECK(waitpid(mock_pid, &status, WUNTRACED) == mock_pid && WIFSTOPPED(status));
    mv_appearance first{};
    first.struct_size = sizeof(first);
    MV_CHECK_EQ(mv_desktop_get_appearance(&first), MV_OK);
    MV_CHECK(!first.has_accent);
    kill(mock_pid, SIGCONT);
    MV_CHECK(accent_becomes(0x0073E5));
    // Settings > Appearance > Color, live; watchers hear of real changes only.
    int calls = 0;
    uint32_t watch = 0;
    MV_CHECK_EQ(mv_desktop_watch_appearance([](const mv_appearance *, void *n) { ++*static_cast<int *>(n); }, &calls,
                                            &watch),
                MV_OK);
    const struct {
        const char *theme;
        long rgb;
    } kThemes[] = {{"Yaru", 0xE95420},         {"Yaru-bark", 0x787859},          {"Yaru-sage-dark", 0x657B69},
                   {"Yaru-olive", 0x4B8501},   {"Yaru-viridian", 0x03875B},      {"Yaru-prussiangreen-dark", 0x308280},
                   {"Yaru-purple", 0x7764D8},  {"Yaru-magenta-dark", 0xB34CB3},  {"Yaru-red", 0xDA3450},
                   {"Yaru-dark-hdpi", 0xE95420}};
    int changes = 0;
    for (const auto &t : kThemes) {
        MV_CHECK(set_gtk_theme(t.theme));
        MV_CHECK(accent_becomes(t.rgb));
        ++changes;
    }
    MV_CHECK(pump_until([&] { return calls == changes; }));
    MV_CHECK(set_gtk_theme("Yaru-dark")); // light to dark: the same orange
    // Themes that say nothing about an accent.
    for (const char *theme : {"HighContrast", "Yarrow", "Yaru-unknown", "Adwaita-dark", ""}) {
        MV_CHECK(set_gtk_theme("Yaru-blue"));
        MV_CHECK(accent_becomes(0x0073E5));
        MV_CHECK(set_gtk_theme(theme));
        MV_CHECK(accent_becomes(-1));
        changes += 2;
    }
    MV_CHECK(pump_until([&] { return calls == changes; }));
    // GNOME 47 and later: the portal's own accent color wins.
    miyov::window::dbus::Writer w;
    for (const double c : {1.0, 0.0, 1.0}) {
        w.f64(c);
    }
    MV_CHECK(tell_mock("SetAccent", "ddd", std::move(w.bytes())));
    MV_CHECK(accent_becomes(0xFF00FF));
    MV_CHECK(set_gtk_theme("Yaru-blue"));
    MV_CHECK(tell_mock("UnsetAccent"));
    MV_CHECK(accent_becomes(0x0073E5));
    changes += 2; // the theme's change under the portal color was none
    MV_CHECK(pump_until([&] { return calls == changes; }));
    MV_CHECK_EQ(calls, changes);
    mv_desktop_unwatch_appearance(watch);
}

// ---- 3. the mock desktop ---------------------------------------------------------------

void test_with_services(mv_tray *tray, TrayLog *tray_log) {
    Mock mock;
    MV_CHECK(mock.start());
    MV_CHECK(mock.wait_ready());
    if (mock.pid <= 0) {
        mock.stop();
        return;
    }

    test_accent(mock.pid);

    // The waiting tray icon registers as soon as the watcher appears, and
    // the mock host activates it and clicks "Mock Click".
    MV_CHECK(pump_until([&] { return mv_tray_get_status(tray) == MV_TRAY_STATUS_VISIBLE; }));
    MV_CHECK(pump_until([&] {
        return tray_count(*tray_log, MV_TRAY_EVENT_ACTIVATE) >= 1U && tray_count(*tray_log, MV_TRAY_EVENT_MENU_ITEM) >= 2U;
    }));
    for (const mv_tray_event &e : tray_log->events) {
        if (e.type == MV_TRAY_EVENT_ACTIVATE) {
            MV_CHECK(e.x == 11 && e.y == 22);
            MV_CHECK(e.tray == tray);
        }
    }
    MV_CHECK(!tray_log->events.empty() && tray_log->events.back().type == MV_TRAY_EVENT_MENU_ITEM &&
             tray_log->events.back().item_id == 3U);
    MV_CHECK(mock.printed("host layout item 3"));
    MV_CHECK(mock.printed("host Activate"));

    // A second icon registers by object path.
    TrayLog second_log;
    mv_tray *second = make_tray(&second_log, "Second tray");
    MV_CHECK(pump_until([&] { return mv_tray_get_status(second) == MV_TRAY_STATUS_VISIBLE; }));
    MV_CHECK_EQ(mv_tray_count(), 2U);
    MV_CHECK_EQ(mv_tray_set_tooltip(second, "Renamed"), MV_OK);
    const mv_icon_image icon{16, 16, 64, g_icon};
    MV_CHECK_EQ(mv_tray_set_icon(second, &icon), MV_OK);
    MV_CHECK_EQ(mv_tray_set_item_flags(second, 6, MV_TRAY_ITEM_CHECKABLE), MV_OK);
    MV_CHECK_EQ(mv_tray_set_item_flags(second, 42, 0), MV_ERROR_NOT_FOUND);
    MV_CHECK_EQ(mv_tray_simulate(second, MV_TRAY_EVENT_SECONDARY, 0), MV_OK);
    MV_CHECK_EQ(mv_tray_simulate(second, MV_TRAY_EVENT_MENU_ITEM, 6), MV_OK);
    MV_CHECK(pump_until([&] {
        return tray_count(second_log, MV_TRAY_EVENT_SECONDARY) == 1U && tray_count(second_log, MV_TRAY_EVENT_MENU_ITEM) == 1U;
    }));
    MV_CHECK(tray_count(*tray_log, MV_TRAY_EVENT_SECONDARY) == 0U); // went to the right icon
    mv_tray_destroy(second);
    MV_CHECK_EQ(mv_tray_count(), 1U);

    // Notifications.
    NotificationLog nlog;
    const uint32_t click = notify(&nlog, "click");
    MV_CHECK(pump_until([&] { return nlog.events.size() >= 2U; }));
    MV_CHECK(nlog.events.size() >= 2U && nlog.events[0].type == MV_NOTIFICATION_EVENT_ACTIVATED &&
             nlog.events[0].id == click && nlog.events[1].type == MV_NOTIFICATION_EVENT_DISMISSED);
    MV_CHECK(mock.printed("notify 7 D-Bus Test click actions=1 entry=dev.miyovui.DbusTest"));

    nlog.events.clear();
    const char *const buttons[] = {"Reply", "Archive"};
    const uint32_t button = notify(&nlog, "button", buttons, 2);
    MV_CHECK(pump_until([&] { return nlog.events.size() >= 2U; }));
    MV_CHECK(nlog.events.size() >= 2U && nlog.events[0].type == MV_NOTIFICATION_EVENT_ACTION &&
             nlog.events[0].action_index == 1U && nlog.events[0].id == button);
    MV_CHECK(mock.printed("notify 8 D-Bus Test button actions=3 entry=dev.miyovui.DbusTest"));

    nlog.events.clear();
    const uint32_t expire = notify(&nlog, "expire");
    MV_CHECK(pump_until([&] { return !nlog.events.empty(); }));
    MV_CHECK(nlog.events.size() == 1U && nlog.events[0].type == MV_NOTIFICATION_EVENT_DISMISSED &&
             nlog.events[0].id == expire);

    nlog.events.clear();
    const uint32_t closed = notify(&nlog, "stays");
    MV_CHECK(pump_until([&] { return mock.printed("notify 10 D-Bus Test stays actions=1 entry=dev.miyovui.DbusTest"); }));
    MV_CHECK(nlog.events.empty());
    MV_CHECK_EQ(mv_notification_close(closed), MV_OK);
    MV_CHECK(pump_until([&] { return !nlog.events.empty(); }));
    MV_CHECK(nlog.events.size() == 1U && nlog.events[0].type == MV_NOTIFICATION_EVENT_DISMISSED &&
             nlog.events[0].id == closed);
    MV_CHECK(mock.printed("notify close 10"));

    // Portal file dialogs.
    mv_file_filter filters[] = {{"Text", "*.txt"}, {"Images", "*.png;*.jpg"}};
    mv_file_dialog_desc d = file_desc(MV_FILE_DIALOG_OPEN, "Pick files");
    d.flags = MV_FILE_DIALOG_MULTIPLE;
    d.filters = filters;
    d.filter_count = 2;
    DialogResult r = run_file_dialog(d);
    MV_CHECK_EQ(r.status, MV_OK);
    MV_CHECK_EQ(r.backend, std::string("portal"));
    MV_CHECK(r.paths.size() == 2U);
    MV_CHECK(r.paths.size() == 2U && r.paths[0] == "/tmp/miyov mock/picked.txt" &&
             r.paths[1] == "/tmp/miyov mock/second\xC3\xA9.txt");
    MV_CHECK_EQ(r.filter_index, 1U);
    MV_CHECK(mock.printed("portal OpenFile Pick files"));

    r = run_file_dialog(file_desc(MV_FILE_DIALOG_OPEN, "cancel"));
    MV_CHECK_EQ(r.status, MV_ERROR_CANCELLED);
    MV_CHECK_EQ(r.backend, std::string("portal"));

    mv_file_dialog_desc save = file_desc(MV_FILE_DIALOG_SAVE, "Save as");
    save.file_name = "out.txt";
    r = run_file_dialog(save);
    MV_CHECK(r.status == MV_OK && r.paths.size() == 1U && r.paths[0] == "/tmp/out.txt");
    MV_CHECK(mock.printed("portal SaveFile Save as"));
    MV_CHECK_EQ(mv_dialog_pending_count(), 0U);

    // The watcher leaves: the icon waits again.
    mock.stop();
    if (mv_test::failures() != 0) {
        std::fprintf(stderr, "mock_desktop printed:\n%s", mock.seen.c_str());
    }
    MV_CHECK(pump_until([&] { return mv_tray_get_status(tray) == MV_TRAY_STATUS_UNAVAILABLE; }));
}

} // namespace

int main() {
    const std::string bus = mv_test::test_env("DBUS_SESSION_BUS_ADDRESS");
    if (bus.empty()) {
        std::puts("skipped: no session bus (run under dbus-run-session)");
        return 77;
    }
    char tmpl[] = "/tmp/miyov-dbus-test-XXXXXX";
    const char *dir = mkdtemp(tmpl);
    MV_CHECK(dir != nullptr);
    if (dir == nullptr) {
        MV_TEST_MAIN_END();
    }
    const std::string empty_dir = dir;
    MV_CHECK_EQ(mv_desktop_set_app_info("dev.miyovui.DbusTest", "D-Bus Test"), MV_OK);

    // A window keeps the loop running; dialogs are modal to it.
    mv_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.title = "D-Bus test";
    wd.width = 200;
    wd.height = 100;
    mv_window *window = nullptr;
    MV_CHECK_EQ(mv_window_create(&wd, &window), MV_OK);

    TrayLog tray_log;
    mv_tray *tray = nullptr;
    test_no_services(&tray, &tray_log, empty_dir);
    test_zenity(empty_dir);
    if (tray != nullptr) {
        test_with_services(tray, &tray_log);
        mv_tray_destroy(tray);
    }
    MV_CHECK_EQ(mv_tray_count(), 0U);
    mv_window_destroy(window);
    for (int i = 0; i < 4; ++i) {
        mv_poll_events();
    }
    std::remove((empty_dir + "/zenity").c_str());
    std::remove((empty_dir + "/zenity.log").c_str());
    rmdir(empty_dir.c_str());
    MV_TEST_MAIN_END();
}
