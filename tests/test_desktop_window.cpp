// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Phase 5, Layer 1 on the headless backend (links only miyov-window):
// owned windows, mv_loop_post / mv_loop_retain, drag and drop between the
// process's windows (mv_window_start_drag + mv_window_simulate_drop), drops
// from "outside" with text and files, the app's answer, refusals, and the
// argument checks of miyov/desktop.h. On Linux it also runs the dialog,
// tray and notification paths with no session bus and
// MIYOV_DIALOG_BACKEND=none (every service missing: MV_ERROR_UNSUPPORTED or
// a FAILED notification, never a hang).

#include "mv_test.hpp"

#include <miyov/desktop.h>
#include <miyov/window.h>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

struct Recorder {
    std::vector<mv_event> events;
    uint32_t answer = MV_DRAG_ACTION_NONE; // set on DRAG_ENTER / OVER
    std::string dropped_text;
    std::vector<std::string> dropped_files;
};

bool record(const mv_event *ev, void *userdata) {
    auto *r = static_cast<Recorder *>(userdata);
    r->events.push_back(*ev);
    if (ev->type == MV_EVENT_DRAG_ENTER || ev->type == MV_EVENT_DRAG_OVER) {
        mv_window_set_drop_action(ev->window, r->answer);
    }
    if (ev->type == MV_EVENT_DROP) {
        char buf[256];
        mv_drag_get_text(ev->window, buf, sizeof(buf));
        r->dropped_text = buf;
        r->dropped_files.clear();
        for (uint32_t i = 0; i < mv_drag_get_file_count(ev->window); ++i) {
            mv_drag_get_file(ev->window, i, buf, sizeof(buf));
            r->dropped_files.emplace_back(buf);
        }
    }
    return true;
}

size_t count(const Recorder &r, uint32_t type) {
    size_t n = 0;
    for (const mv_event &e : r.events) {
        n += e.type == type ? 1U : 0U;
    }
    return n;
}

const mv_event *last(const Recorder &r, uint32_t type) {
    for (auto it = r.events.rbegin(); it != r.events.rend(); ++it) {
        if (it->type == type) {
            return &*it;
        }
    }
    return nullptr;
}

mv_window *make_window(const char *title, mv_window *owner = nullptr) {
    mv_window_desc d{};
    d.struct_size = sizeof(d);
    d.title = title;
    d.width = 320;
    d.height = 240;
    d.owner = owner;
    mv_window *w = nullptr;
    MV_CHECK_EQ(mv_window_create(&d, &w), MV_OK);
    return w;
}

void pump() {
    for (int i = 0; i < 4; ++i) {
        mv_poll_events();
    }
}

// ---- owned windows ------------------------------------------------------------

void test_owner() {
    mv_window *main = make_window("main");
    mv_window *tool = make_window("tool", main);
    MV_CHECK(mv_window_get_owner(tool) == main);
    MV_CHECK(mv_window_get_owner(main) == nullptr);
    MV_CHECK_EQ(mv_window_set_owner(main, tool), MV_ERROR_INVALID_ARGUMENT); // a cycle
    MV_CHECK_EQ(mv_window_set_owner(tool, tool), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_window_set_owner(tool, nullptr), MV_OK);
    MV_CHECK(mv_window_get_owner(tool) == nullptr);
    MV_CHECK_EQ(mv_window_set_owner(tool, main), MV_OK);

    // A Phase 4 caller (smaller struct_size) gets no owner and still works.
    mv_window_desc old{};
    old.struct_size = static_cast<uint32_t>(offsetof(mv_window_desc, owner));
    old.width = 100;
    old.height = 100;
    mv_window *legacy = nullptr;
    MV_CHECK_EQ(mv_window_create(&old, &legacy), MV_OK);
    MV_CHECK(mv_window_get_owner(legacy) == nullptr);

    // Destroying the owner makes owned windows top-level.
    mv_window_destroy(main);
    MV_CHECK(mv_window_get_owner(tool) == nullptr);
    mv_window_destroy(tool);
    mv_window_destroy(legacy);
    pump();
}

// ---- loop tasks and retain --------------------------------------------------------

void test_loop() {
    std::vector<int> order;
    auto push = [](void *ud) { static_cast<std::vector<int> *>(ud)->push_back(static_cast<int>(
                                   static_cast<std::vector<int> *>(ud)->size())); };
    MV_CHECK_EQ(mv_loop_post(nullptr, nullptr), MV_ERROR_INVALID_ARGUMENT);
    std::thread worker([&] {
        for (int i = 0; i < 3; ++i) {
            mv_loop_post(push, &order);
        }
    });
    worker.join();
    // No window open: mv_wait_events still runs posted tasks while retained.
    mv_loop_retain();
    MV_CHECK(mv_wait_events(50));
    MV_CHECK_EQ(order.size(), 3U);
    MV_CHECK(order.size() == 3 && order[0] == 0 && order[2] == 2);
    // Retained: blocks (here for 20 ms) and keeps returning true.
    const auto t0 = std::chrono::steady_clock::now();
    MV_CHECK(mv_wait_events(20));
    MV_CHECK(std::chrono::steady_clock::now() - t0 >= std::chrono::milliseconds(15));
    mv_loop_release();
    MV_CHECK(!mv_wait_events(0)); // nothing keeps it alive any more
}

// ---- drag and drop ------------------------------------------------------------------

void test_drop_from_outside() {
    mv_window *w = make_window("target");
    Recorder rec;
    mv_window_set_event_callback(w, record, &rec);
    const char *files[] = {"/tmp/a b.txt", "/tmp/\xC3\xA9t\xC3\xA9.png"};
    mv_drag_data data{};
    data.struct_size = sizeof(data);
    data.text = "hello drop";
    data.text_length = SIZE_MAX;
    data.files = files;
    data.file_count = 2;

    // Not a drop target yet.
    MV_CHECK_EQ(mv_window_simulate_drop(w, MV_EVENT_DRAG_ENTER, mv_point{10, 10}, &data, MV_DRAG_ACTION_COPY),
                MV_ERROR_INVALID_STATE);
    MV_CHECK_EQ(mv_window_set_drop_target(w, 0x80), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_window_set_drop_target(w, MV_DRAG_FORMAT_FILES | MV_DRAG_FORMAT_TEXT), MV_OK);
    // DROP without ENTER first.
    MV_CHECK_EQ(mv_window_simulate_drop(w, MV_EVENT_DROP, mv_point{10, 10}, &data, MV_DRAG_ACTION_COPY),
                MV_ERROR_INVALID_STATE);

    rec.answer = MV_DRAG_ACTION_COPY;
    MV_CHECK_EQ(mv_window_simulate_drop(w, MV_EVENT_DRAG_ENTER, mv_point{10, 20}, &data,
                                        MV_DRAG_ACTION_COPY | MV_DRAG_ACTION_MOVE),
                MV_OK);
    pump();
    const mv_event *enter = last(rec, MV_EVENT_DRAG_ENTER);
    MV_CHECK(enter != nullptr);
    if (enter != nullptr) {
        MV_CHECK_EQ(enter->data.drag.formats, static_cast<uint32_t>(MV_DRAG_FORMAT_FILES | MV_DRAG_FORMAT_TEXT));
        MV_CHECK_EQ(enter->data.drag.actions, static_cast<uint32_t>(MV_DRAG_ACTION_COPY | MV_DRAG_ACTION_MOVE));
        MV_CHECK(enter->data.drag.position.y == 20.0f);
        MV_CHECK(!enter->data.drag.from_self);
    }
    MV_CHECK_EQ(mv_window_get_drop_action(w), static_cast<uint32_t>(MV_DRAG_ACTION_COPY));
    // An answer the source does not allow counts as a refusal.
    MV_CHECK_EQ(mv_window_set_drop_action(w, MV_DRAG_ACTION_LINK), MV_OK);
    MV_CHECK_EQ(mv_window_get_drop_action(w), static_cast<uint32_t>(MV_DRAG_ACTION_NONE));
    MV_CHECK_EQ(mv_window_set_drop_action(w, 3), MV_ERROR_INVALID_ARGUMENT);
    rec.answer = MV_DRAG_ACTION_MOVE;
    MV_CHECK_EQ(mv_window_simulate_drop(w, MV_EVENT_DRAG_OVER, mv_point{30, 40}, &data, 0), MV_OK);
    pump();
    MV_CHECK_EQ(mv_window_get_drop_action(w), static_cast<uint32_t>(MV_DRAG_ACTION_MOVE));
    MV_CHECK_EQ(mv_window_simulate_drop(w, MV_EVENT_DROP, mv_point{30, 40}, &data,
                                        MV_DRAG_ACTION_COPY | MV_DRAG_ACTION_MOVE),
                MV_OK);
    pump();
    const mv_event *drop = last(rec, MV_EVENT_DROP);
    MV_CHECK(drop != nullptr);
    if (drop != nullptr) {
        MV_CHECK_EQ(drop->data.drag.action, static_cast<uint32_t>(MV_DRAG_ACTION_MOVE));
    }
    MV_CHECK(rec.dropped_text == "hello drop");
    MV_CHECK_EQ(rec.dropped_files.size(), 2U);
    if (rec.dropped_files.size() == 2) {
        MV_CHECK(rec.dropped_files[0] == "/tmp/a b.txt");
        MV_CHECK(rec.dropped_files[1] == "/tmp/\xC3\xA9t\xC3\xA9.png");
    }
    // The data stays readable after the event; a short buffer is cut at a
    // code point and the full length returned.
    char small[4];
    MV_CHECK_EQ(mv_drag_get_text(w, small, sizeof(small)), 10U);
    MV_CHECK(std::strcmp(small, "hel") == 0);
    char path[8];
    MV_CHECK_EQ(mv_drag_get_file(w, 1, path, sizeof(path)), std::strlen(files[1]));
    MV_CHECK_EQ(mv_drag_get_file(w, 2, path, sizeof(path)), 0U);

    // Refused: the app sees DRAG_LEAVE instead of DROP.
    rec.events.clear();
    rec.answer = MV_DRAG_ACTION_NONE;
    mv_window_simulate_drop(w, MV_EVENT_DRAG_ENTER, mv_point{5, 5}, &data, MV_DRAG_ACTION_COPY);
    pump();
    mv_window_simulate_drop(w, MV_EVENT_DROP, mv_point{5, 5}, &data, MV_DRAG_ACTION_COPY);
    pump();
    MV_CHECK_EQ(count(rec, MV_EVENT_DROP), 0U);
    MV_CHECK_EQ(count(rec, MV_EVENT_DRAG_LEAVE), 1U);

    // Text-only target: files-only drags are not offered.
    mv_window_set_drop_target(w, MV_DRAG_FORMAT_TEXT);
    mv_drag_data only_files{};
    only_files.struct_size = sizeof(only_files);
    only_files.files = files;
    only_files.file_count = 1;
    MV_CHECK_EQ(mv_window_simulate_drop(w, MV_EVENT_DRAG_ENTER, mv_point{5, 5}, &only_files, MV_DRAG_ACTION_COPY),
                MV_ERROR_INVALID_STATE);
    mv_window_destroy(w);
    pump();
}

void test_drag_between_windows() {
    mv_window *src = make_window("source");
    mv_window *dst = make_window("target");
    Recorder rs;
    Recorder rd;
    mv_window_set_event_callback(src, record, &rs);
    mv_window_set_event_callback(dst, record, &rd);
    mv_window_set_drop_target(dst, MV_DRAG_FORMAT_TEXT);

    mv_drag_data bad{};
    bad.struct_size = sizeof(bad);
    MV_CHECK_EQ(mv_window_start_drag(src, &bad, MV_DRAG_ACTION_COPY), MV_ERROR_INVALID_ARGUMENT); // empty
    mv_drag_data data{};
    data.struct_size = sizeof(data);
    data.text = "moved text";
    data.text_length = 5; // "moved"
    MV_CHECK_EQ(mv_window_start_drag(src, &data, 0), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_window_start_drag(src, &data, MV_DRAG_ACTION_MOVE | MV_DRAG_ACTION_COPY), MV_OK);
    MV_CHECK_EQ(mv_window_start_drag(src, &data, MV_DRAG_ACTION_COPY), MV_ERROR_INVALID_STATE); // one at a time

    rd.answer = MV_DRAG_ACTION_MOVE;
    // data NULL: the running drag's payload.
    MV_CHECK_EQ(mv_window_simulate_drop(dst, MV_EVENT_DRAG_ENTER, mv_point{50, 50}, nullptr, 0), MV_OK);
    pump();
    const mv_event *enter = last(rd, MV_EVENT_DRAG_ENTER);
    MV_CHECK(enter != nullptr && enter->data.drag.from_self);
    MV_CHECK(enter != nullptr &&
             enter->data.drag.actions == static_cast<uint32_t>(MV_DRAG_ACTION_MOVE | MV_DRAG_ACTION_COPY));
    MV_CHECK_EQ(mv_window_simulate_drop(dst, MV_EVENT_DROP, mv_point{50, 50}, nullptr, 0), MV_OK);
    pump();
    MV_CHECK(rd.dropped_text == "moved");
    const mv_event *fin = last(rs, MV_EVENT_DRAG_FINISHED);
    MV_CHECK(fin != nullptr);
    if (fin != nullptr) {
        MV_CHECK_EQ(fin->data.drag.action, static_cast<uint32_t>(MV_DRAG_ACTION_MOVE));
    }
    // The drag is over: a new one may start.
    MV_CHECK_EQ(mv_window_start_drag(src, &data, MV_DRAG_ACTION_COPY), MV_OK);
    // Destroying the source abandons it.
    mv_window_destroy(src);
    MV_CHECK_EQ(mv_window_start_drag(dst, &data, MV_DRAG_ACTION_COPY), MV_OK);
    mv_window_destroy(dst);
    pump();
}

// ---- desktop.h argument checks ------------------------------------------------------

struct DialogResult {
    bool called = false;
    mv_result status = MV_OK;
    std::string backend;
};

void on_dialog(const mv_dialog_result *r, void *userdata) {
    auto *out = static_cast<DialogResult *>(userdata);
    out->called = true;
    out->status = r->status;
    out->backend = r->backend != nullptr ? r->backend : "";
}

struct NotificationLog {
    std::vector<mv_notification_event> events;
};

void on_notification(const mv_notification_event *ev, void *userdata) {
    static_cast<NotificationLog *>(userdata)->events.push_back(*ev);
}

void wait_until(const bool &flag) {
    for (int i = 0; i < 200 && !flag; ++i) {
        mv_wait_events(10);
    }
}

void test_desktop_arguments() {
    MV_CHECK_EQ(mv_desktop_set_app_info(nullptr, nullptr), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_desktop_set_app_info("bad id!", "x"), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_desktop_set_app_info("dev.miyovui.DesktopTest", "Desktop Test"), MV_OK);

    mv_file_dialog_desc fd{};
    fd.struct_size = sizeof(fd);
    MV_CHECK_EQ(mv_file_dialog_show(&fd, nullptr, nullptr), MV_ERROR_INVALID_ARGUMENT);
    fd.kind = 7;
    DialogResult dr;
    MV_CHECK_EQ(mv_file_dialog_show(&fd, on_dialog, &dr), MV_ERROR_INVALID_ARGUMENT);
    fd.kind = MV_FILE_DIALOG_OPEN;
    fd.filter_count = 1; // filters NULL
    MV_CHECK_EQ(mv_file_dialog_show(&fd, on_dialog, &dr), MV_ERROR_INVALID_ARGUMENT);

    mv_message_box_desc md{};
    md.struct_size = sizeof(md);
    MV_CHECK_EQ(mv_message_box_show(&md, on_dialog, &dr), MV_ERROR_INVALID_ARGUMENT); // no message

    mv_tray_desc td{};
    td.struct_size = sizeof(td);
    mv_tray *tray = nullptr;
    MV_CHECK_EQ(mv_tray_create(&td, &tray), MV_ERROR_INVALID_ARGUMENT); // no icon
    MV_CHECK(tray == nullptr);
    MV_CHECK_EQ(mv_tray_count(), 0U);

    mv_notification_desc nd{};
    nd.struct_size = sizeof(nd);
    MV_CHECK_EQ(mv_notification_show(&nd, nullptr), MV_ERROR_INVALID_ARGUMENT); // no title
    const char *four[] = {"a", "b", "c", "d"};
    nd.title = "t";
    nd.actions = four;
    nd.action_count = 4;
    MV_CHECK_EQ(mv_notification_show(&nd, nullptr), MV_ERROR_INVALID_ARGUMENT); // at most 3
}

#if !defined(_WIN32)
// No session bus and no dialog service: everything reports, nothing hangs.
void test_no_services() {
    mv_window *keep = make_window("keep"); // the loop runs while results come
    mv_message_box_desc md{};
    md.struct_size = sizeof(md);
    md.message = "Hello";
    DialogResult mr;
    MV_CHECK_EQ(mv_message_box_show(&md, on_dialog, &mr), MV_OK);
    MV_CHECK(!mr.called); // never from inside the call
    MV_CHECK_EQ(mv_dialog_pending_count(), 1U);
    wait_until(mr.called);
    MV_CHECK(mr.called);
    MV_CHECK_EQ(mr.status, MV_ERROR_UNSUPPORTED);
    MV_CHECK_EQ(mv_dialog_pending_count(), 0U);

    mv_file_dialog_desc fd{};
    fd.struct_size = sizeof(fd);
    fd.kind = MV_FILE_DIALOG_SAVE;
    DialogResult fr;
    MV_CHECK_EQ(mv_file_dialog_show(&fd, on_dialog, &fr), MV_OK);
    wait_until(fr.called);
    MV_CHECK_EQ(fr.status, MV_ERROR_UNSUPPORTED);

    uint8_t px[16 * 16 * 4] = {};
    mv_tray_desc td{};
    td.struct_size = sizeof(td);
    td.icon = mv_icon_image{16, 16, 64, px};
    mv_tray *tray = nullptr;
    MV_CHECK_EQ(mv_tray_create(&td, &tray), MV_ERROR_UNSUPPORTED); // no bus, no tray host

    NotificationLog log;
    mv_notification_desc nd{};
    nd.struct_size = sizeof(nd);
    nd.title = "Hi";
    nd.callback = on_notification;
    nd.userdata = &log;
    uint32_t id = 0;
    MV_CHECK_EQ(mv_notification_show(&nd, &id), MV_OK);
    MV_CHECK(id != 0);
    for (int i = 0; i < 100 && log.events.empty(); ++i) {
        mv_wait_events(10);
    }
    MV_CHECK_EQ(log.events.size(), 1U);
    MV_CHECK(!log.events.empty() && log.events[0].type == MV_NOTIFICATION_EVENT_FAILED && log.events[0].id == id);
    mv_window_destroy(keep);
    pump();
}
#endif

} // namespace

int main() {
#if !defined(_WIN32)
    // A clean slate: no session bus, no dialog helper.
    unsetenv("DBUS_SESSION_BUS_ADDRESS");
    setenv("XDG_RUNTIME_DIR", "/nonexistent-miyov-test", 1);
    setenv("MIYOV_DIALOG_BACKEND", "none", 1);
#endif
    test_owner();
    test_loop();
    test_drop_from_outside();
    test_drag_between_windows();
    test_desktop_arguments();
#if !defined(_WIN32)
    test_no_services();
#endif
    MV_TEST_MAIN_END();
}
