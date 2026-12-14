// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// AccessKit -> AT-SPI end to end, on a private Xvfb (x11_session.sh) and a
// private D-Bus + AT-SPI bus (atspi_session.sh), never your desktop:
//   - a window with an accessibility tree (buttons, check box, text input)
//     is attached through vx_a11y_tree_attach;
//   - atspi_check.py reads it with pyatspi like a screen reader: roles,
//     names, description, states, focus, on-screen extents at scale 1.5,
//     and the text input's text (Text interface: characters, words,
//     selection, caret, character extents);
//   - it invokes the button's click action; the action handler runs on
//     AccessKit's thread, the app renames the button on its own thread and
//     publishes, and the client sees the new name;
//   - afterwards the process (all threads, AccessKit's included) stays
//     within the idle budget of 1 wakeup per second.

#include <vexel/a11y.h>
#include <vexel/vexel.h>

#include <dirent.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

extern char **environ;

namespace {

int failures = 0;

void check(bool ok, const std::string &what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    std::fflush(stdout);
    failures += ok ? 0 : 1;
}

struct Actions {
    std::atomic<int> clicks{0};
    std::atomic<vx_a11y_node_id> target{0};
};

// AccessKit's thread: only record the request (see vx_a11y_action_fn).
void on_action(const vx_a11y_action_request *request, void *userdata) {
    auto &a = *static_cast<Actions *>(userdata);
    if (request->action == VX_A11Y_ACTION_CLICK) {
        a.target.store(request->target);
        a.clicks.fetch_add(1);
        vx_wake_event_loop();
    }
}

// Context switches of every thread of this process (a wakeup costs one).
long long context_switches() {
    long long total = 0;
    DIR *dir = opendir("/proc/self/task");
    if (dir == nullptr) {
        return -1;
    }
    while (dirent *e = readdir(dir)) {
        if (e->d_name[0] == '.') {
            continue;
        }
        std::ifstream status(std::string("/proc/self/task/") + e->d_name + "/status");
        std::string line;
        while (std::getline(status, line)) {
            if (line.rfind("voluntary_ctxt_switches:", 0) == 0 || line.rfind("nonvoluntary_ctxt_switches:", 0) == 0) {
                total += std::atoll(line.c_str() + line.find(':') + 1);
            }
        }
    }
    closedir(dir);
    return total;
}

int thread_count() {
    int n = 0;
    DIR *dir = opendir("/proc/self/task");
    while (dir != nullptr && readdir(dir) != nullptr) {
        ++n;
    }
    if (dir != nullptr) {
        closedir(dir);
    }
    return n - 2; // . and ..
}

} // namespace

int main(int argc, char **argv) {
    if (std::getenv("VEXEL_TEST_PRIVATE_DISPLAY") == nullptr || argc < 2) {
        std::puts("SKIP  run through x11_session.sh + atspi_session.sh with atspi_check.py");
        return 77;
    }
    setenv("VEXEL_WINDOW_BACKEND", "x11", 1);
    const char *kName = "VexelUI a11y test";

    vx_window_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.title = kName;
    desc.width = 400;
    desc.height = 240;
    desc.flags = VX_WINDOW_HIDDEN; // attach first, as Windows requires
    vx_window *window = nullptr;
    if (vx_window_create(&desc, &window) != VX_OK) {
        std::puts("FAIL  vx_window_create");
        return 1;
    }

    vx_a11y_tree *tree = nullptr;
    vx_a11y_tree_create(&tree);
    vx_a11y_node *root = vx_a11y_tree_root(tree);
    vx_a11y_node_set_label(root, kName);
    vx_a11y_node *button = nullptr;
    vx_a11y_node_add_child(root, VX_A11Y_ROLE_BUTTON, &button);
    vx_a11y_node_set_label(button, "Save changes");
    const vx_rect button_rect{10.0f, 20.0f, 120.0f, 30.0f};
    vx_a11y_node_set_bounds(button, &button_rect);
    vx_a11y_node_set_state(button, VX_A11Y_STATE_FOCUSABLE);
    vx_a11y_node_add_action(button, VX_A11Y_ACTION_CLICK);
    vx_a11y_node *box = nullptr;
    vx_a11y_node_add_child(root, VX_A11Y_ROLE_CHECKBOX, &box);
    vx_a11y_node_set_label(box, "Wrap lines");
    vx_a11y_node_set_state(box, VX_A11Y_STATE_FOCUSABLE | VX_A11Y_STATE_CHECKED);
    const vx_rect box_rect{10.0f, 60.0f, 120.0f, 24.0f};
    vx_a11y_node_set_bounds(box, &box_rect);
    vx_a11y_node *entry = nullptr;
    vx_a11y_node_add_child(root, VX_A11Y_ROLE_TEXT_INPUT, &entry);
    vx_a11y_node_set_label(entry, "Search");
    vx_a11y_node_set_description(entry, "Find in document");
    vx_a11y_node_set_value(entry, "\xE4\xBD\xA0\xE5\xA5\xBD world");
    const vx_rect entry_rect{10.0f, 100.0f, 300.0f, 28.0f};
    vx_a11y_node_set_bounds(entry, &entry_rect);
    vx_a11y_node_set_state(entry, VX_A11Y_STATE_FOCUSABLE);
    // Its text as one run: 8 characters, two words, "你好" selected.
    static const char entry_text[] = "\xE4\xBD\xA0\xE5\xA5\xBD world";
    static const uint8_t entry_lengths[] = {3, 3, 1, 1, 1, 1, 1, 1};
    static const float entry_positions[] = {0.0f, 14.0f, 28.0f, 34.0f, 44.0f, 52.0f, 58.0f, 62.0f};
    static const float entry_widths[] = {14.0f, 14.0f, 6.0f, 10.0f, 8.0f, 6.0f, 4.0f, 8.0f};
    static const uint8_t entry_words[] = {0, 3};
    vx_a11y_text_run run{};
    run.struct_size = sizeof(run);
    run.direction = VX_A11Y_TEXT_LTR;
    run.text_utf8 = entry_text;
    run.text_length = sizeof(entry_text) - 1;
    run.bounds = vx_rect{12.0f, 104.0f, 70.0f, 20.0f};
    run.char_lengths = entry_lengths;
    run.char_positions = entry_positions;
    run.char_widths = entry_widths;
    run.word_starts = entry_words;
    run.char_count = 8;
    run.word_count = 2;
    vx_a11y_node_set_text_runs(entry, &run, 1);
    vx_a11y_node_set_text_selection(entry, vx_a11y_text_position{0, 0}, vx_a11y_text_position{0, 2});
    vx_a11y_node *disabled = nullptr;
    vx_a11y_node_add_child(root, VX_A11Y_ROLE_BUTTON, &disabled);
    vx_a11y_node_set_label(disabled, "Disabled");
    vx_a11y_node_set_state(disabled, VX_A11Y_STATE_DISABLED);
    vx_a11y_tree_set_focus(tree, vx_a11y_node_get_id(button));

    Actions actions;
    vx_a11y_tree_set_action_handler(tree, on_action, &actions);
    const int threads_before = thread_count();

    vx_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    vx_window_get_surface(window, &surface);
    surface.dpi_scale = 1.5f; // exercise the root transform on a 1x Xvfb
    check(vx_a11y_tree_attach(tree, &surface) == VX_OK, "attach to the X11 window (AT-SPI adapter)");
    check(vx_a11y_tree_attach(tree, &surface) == VX_ERROR_ALREADY_EXISTS, "second attach is refused");
    const vx_rect outer{100.0f, 20.0f, 600.0f, 390.0f};
    const vx_rect inner{100.0f, 50.0f, 600.0f, 360.0f};
    vx_a11y_tree_set_window_bounds(tree, &outer, &inner);
    vx_window_show(window);
    vx_a11y_tree_set_window_focused(tree, true);

    // Run the AT-SPI client while this thread keeps the loop going.
    std::string script = argv[1];
    const char *child_argv[] = {
        "sh", "-c",
        "for p in python3 python3.12 /usr/bin/python3; do "
        "\"$p\" -I -c 'import pyatspi' 2>/dev/null && exec \"$p\" -I \"$0\" \"$@\"; done; "
        "echo 'SKIP  no python3 with pyatspi (apt install python3-pyatspi)'; exit 77",
        script.c_str(), kName, nullptr};
    pid_t pid = 0;
    if (posix_spawnp(&pid, "sh", nullptr, nullptr, const_cast<char *const *>(child_argv), environ) != 0) {
        std::puts("FAIL  could not start the AT-SPI client");
        return 1;
    }
    int status = 0;
    bool renamed = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (waitpid(pid, &status, WNOHANG) == 0) {
        if (std::chrono::steady_clock::now() > deadline) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            check(false, "AT-SPI client timed out");
            break;
        }
        vx_wait_events(20);
        if (!renamed && actions.clicks.load() > 0) {
            renamed = true;
            vx_a11y_node_set_label(button, "Saved");
        }
        vx_a11y_tree_publish(tree);
    }
    const int client_rc = WIFEXITED(status) ? WEXITSTATUS(status) : 99;
    if (client_rc == 77) {
        vx_a11y_tree_destroy(tree);
        vx_window_destroy(window);
        return 77;
    }
    check(client_rc == 0, "AT-SPI client checks (" + std::to_string(client_rc) + " failed)");
    check(actions.clicks.load() == 1 && actions.target.load() == vx_a11y_node_get_id(button),
          "click action reached the handler for the button");
    check(vx_a11y_tree_is_active(tree), "adapter reports an active assistive technology");
    check(vx_a11y_tree_pending_count(tree) == 0, "nothing left to publish");

    // Idle budget with the adapter attached and AT-SPI enabled: the event
    // loop blocks, AccessKit's thread must not poll.
    vx_wait_events(500);
    const int threads = thread_count();
    const long long before = context_switches();
    const auto t0 = std::chrono::steady_clock::now();
    vx_wait_events(5000); // nothing to do: blocks the whole time
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const long long switches = context_switches() - before;
    std::printf("INFO  %d threads (%d before attach), %lld context switches in %.1f s idle\n", threads,
                threads_before, switches, seconds);
    check(switches >= 0 && static_cast<double>(switches) <= seconds + 2.0,
          "idle with AccessKit attached: <= 1 wakeup/s across all threads");

    check(vx_a11y_tree_detach(tree) == VX_OK && !vx_a11y_tree_is_active(tree), "detach");
    vx_a11y_tree_destroy(tree);
    vx_window_destroy(window);
    std::printf("%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
