// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// AccessKit -> AT-SPI end to end, on a private Xvfb (x11_session.sh) and a
// private D-Bus + AT-SPI bus (atspi_session.sh), never your desktop:
//   - a window with an accessibility tree (buttons, check box, text input)
//     is attached through vx_a11y_tree_attach, and its place on screen
//     (vx_window_get_screen_bounds) is passed on with
//     vx_a11y_tree_set_window_bounds at attach and on every VX_EVENT_MOVE;
//   - atspi_check.py reads it with pyatspi like a screen reader: roles,
//     names, description, states, focus, and the text input's text (Text
//     interface: characters, words, selection, caret);
//   - on-screen extents: the window is moved (XMoveWindow, through the
//     window manager when there is one) and after each move the client
//     checks that the button, the frame and a character of the text input
//     are reported where they are drawn. "Where they are drawn" is measured
//     here, independently of vexel-window: the client-area origin from this
//     test's own X connection (XTranslateCoordinates, _NET_FRAME_EXTENTS)
//     plus the node's logical rect times the window's scale, and the root
//     window's pixels must show the button's and the text's colors there;
//   - the client moves the window itself by invoking a "Move window"
//     button, which the app handles on its own thread;
//   - it invokes the button's click action; the action handler runs on
//     AccessKit's thread, the app renames the button on its own thread and
//     publishes, and the client sees the new name;
//   - afterwards the process (all threads, AccessKit's included) stays
//     within the idle budget of 1 wakeup per second.
//
// Run with VEXEL_SCALE=1.0 and 1.5 (ctest does both), with no window
// manager and under openbox with a decorated window (--decorated: the frame
// differs from the client area and the window is reparented).

#include <vexel/a11y.h>
#include <vexel/vexel.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include <dirent.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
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

std::string rect_text(const vx_irect &r) {
    return std::to_string(r.x) + "," + std::to_string(r.y) + " " + std::to_string(r.width) + "x" +
           std::to_string(r.height);
}

bool same(const vx_irect &a, const vx_irect &b) {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

// Logical layout (even numbers: whole pixels at scale 1.5 too).
const vx_rect kButtonRect{10.0f, 20.0f, 120.0f, 30.0f};
const vx_rect kBoxRect{10.0f, 60.0f, 120.0f, 24.0f};
const vx_rect kEntryRect{10.0f, 100.0f, 300.0f, 28.0f};
const vx_rect kRunRect{12.0f, 104.0f, 70.0f, 20.0f};
const vx_rect kMoveRect{200.0f, 20.0f, 120.0f, 30.0f};
constexpr vx_color kBackground{1.0f, 1.0f, 1.0f, 1.0f};
constexpr vx_color kButtonColor{0.90f, 0.10f, 0.10f, 1.0f}; // red
constexpr vx_color kRunColor{0.10f, 0.20f, 0.90f, 1.0f};    // blue

// Where the test moves the window (requested position of the window, frame
// included when a window manager decorates it).
const int kTargets[][2] = {{137, 91}, {1203, 655}, {64, 600}};
constexpr int kTargetCount = 3;

struct Actions {
    std::atomic<int> clicks{0};
    std::atomic<vx_a11y_node_id> target{0};
    std::atomic<int> moves{0};
    vx_a11y_node_id move_button = 0;
};

// AccessKit's thread: only record the request (see vx_a11y_action_fn).
void on_action(const vx_a11y_action_request *request, void *userdata) {
    auto &a = *static_cast<Actions *>(userdata);
    if (request->action != VX_A11Y_ACTION_CLICK) {
        return;
    }
    if (request->target == a.move_button) {
        a.moves.fetch_add(1);
    } else {
        a.target.store(request->target);
        a.clicks.fetch_add(1);
    }
    vx_wake_event_loop();
}

struct App {
    vx_window *window = nullptr;
    vx_canvas *canvas = nullptr;
    vx_a11y_tree *tree = nullptr;
    int paints = 0;
    int moves = 0; // VX_EVENT_MOVE received
    bool failed = false;

    // What the screen reader needs: the window's place on screen.
    void publish_window_bounds() const {
        vx_irect client{};
        vx_irect frame{};
        if (vx_window_get_screen_bounds(window, &client, &frame) != VX_OK) {
            return;
        }
        const auto to_rect = [](const vx_irect &r) {
            return vx_rect{static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.width),
                           static_cast<float>(r.height)};
        };
        const vx_rect outer = to_rect(frame);
        const vx_rect inner = to_rect(client);
        vx_a11y_tree_set_window_bounds(tree, &outer, &inner);
    }

    void paint(const vx_irect &damage) {
        if (vx_canvas_begin_frame(canvas, &damage) != VX_OK) {
            failed = true;
            return;
        }
        vx_canvas_clear(canvas, kBackground);
        vx_canvas_fill_rect(canvas, &kButtonRect, kButtonColor);
        vx_canvas_fill_rect(canvas, &kRunRect, kRunColor);
        if (vx_canvas_end_frame(canvas) != VX_OK) {
            failed = true;
        }
        ++paints;
    }

    static bool on_event(const vx_event *ev, void *userdata) {
        App &app = *static_cast<App *>(userdata);
        switch (ev->type) {
        case VX_EVENT_RESIZE: {
            vx_surface_desc surface{};
            vx_window_get_surface(app.window, &surface);
            app.failed = app.failed || vx_canvas_resize(app.canvas, &surface) != VX_OK;
            break;
        }
        case VX_EVENT_PAINT: app.paint(ev->data.paint.damage); break;
        case VX_EVENT_MOVE:
            ++app.moves;
            app.publish_window_bounds();
            break;
        default: break;
        }
        return true;
    }
};

// The test's own view of the X server: a second connection, so nothing
// here goes through vexel-window.
class Observer {
  public:
    explicit Observer(Window window) : dpy_(XOpenDisplay(nullptr)), win_(window) {}
    ~Observer() {
        if (dpy_ != nullptr) {
            XCloseDisplay(dpy_);
        }
    }
    Observer(const Observer &) = delete;
    Observer &operator=(const Observer &) = delete;

    bool ok() const { return dpy_ != nullptr; }

    // Reparented into a window manager's frame.
    bool framed() const {
        Window root = 0;
        Window parent = 0;
        Window *children = nullptr;
        unsigned int n = 0;
        if (XQueryTree(dpy_, win_, &root, &parent, &children, &n) == 0) {
            return false;
        }
        if (children != nullptr) {
            XFree(children);
        }
        return parent != root;
    }

    // Client area on the root window.
    vx_irect client() const {
        Window child = 0;
        int x = 0;
        int y = 0;
        XWindowAttributes attrs{};
        XTranslateCoordinates(dpy_, win_, DefaultRootWindow(dpy_), 0, 0, &x, &y, &child);
        XGetWindowAttributes(dpy_, win_, &attrs);
        return vx_irect{x, y, attrs.width, attrs.height};
    }

    // Client area plus the window manager's decorations.
    vx_irect frame() const {
        const vx_irect c = client();
        long e[4] = {0, 0, 0, 0}; // left, right, top, bottom
        Atom type = 0;
        int format = 0;
        unsigned long count = 0;
        unsigned long after = 0;
        unsigned char *data = nullptr;
        if (XGetWindowProperty(dpy_, win_, XInternAtom(dpy_, "_NET_FRAME_EXTENTS", False), 0, 4, False,
                               XA_CARDINAL, &type, &format, &count, &after, &data) == Success &&
            data != nullptr) {
            if (format == 32 && count == 4) {
                std::memcpy(e, data, sizeof(e));
            }
            XFree(data);
        }
        return vx_irect{c.x - static_cast<int>(e[0]), c.y - static_cast<int>(e[2]),
                        c.width + static_cast<int>(e[0] + e[1]), c.height + static_cast<int>(e[2] + e[3])};
    }

    // What is on screen at (x, y) (Xvfb has no compositor).
    bool pixel_is(int x, int y, const vx_color &c) const {
        XImage *img = XGetImage(dpy_, DefaultRootWindow(dpy_), x, y, 1, 1, AllPlanes, ZPixmap);
        if (img == nullptr) {
            return false;
        }
        const unsigned long p = XGetPixel(img, 0, 0);
        XDestroyImage(img);
        const auto near = [](unsigned long v, float f) {
            return std::abs(static_cast<int>(v & 0xFFU) - static_cast<int>(std::lround(f * 255.0f))) <= 12;
        };
        return near(p >> 16U, c.r) && near(p >> 8U, c.g) && near(p, c.b);
    }

    // `r` is drawn in `c`: just inside each corner, and not just outside.
    bool drawn(const vx_irect &r, const vx_color &c) const {
        return pixel_is(r.x, r.y, c) && pixel_is(r.x + r.width - 1, r.y, c) && pixel_is(r.x, r.y + r.height - 1, c) &&
               pixel_is(r.x + r.width - 1, r.y + r.height - 1, c) && !pixel_is(r.x - 1, r.y, c) &&
               !pixel_is(r.x, r.y - 1, c) && !pixel_is(r.x + r.width, r.y + r.height - 1, c) &&
               !pixel_is(r.x + r.width - 1, r.y + r.height, c);
    }

  private:
    Display *dpy_;
    Window win_;
};

// x11_session.sh wm: wait until the window manager runs (owns WM_S0 and
// advertises EWMH), so it manages the window from its first map.
bool wait_for_wm() {
    const char *expect = std::getenv("VEXEL_TEST_EXPECT_WM");
    if (expect == nullptr || std::strcmp(expect, "1") != 0) {
        return true;
    }
    Display *d = XOpenDisplay(nullptr);
    if (d == nullptr) {
        return false;
    }
    const Atom wm_s0 = XInternAtom(d, "WM_S0", False);
    const Atom supporting = XInternAtom(d, "_NET_SUPPORTING_WM_CHECK", False);
    bool ready = false;
    for (int i = 0; i < 150 && !ready; ++i) {
        Atom type = 0;
        int format = 0;
        unsigned long count = 0;
        unsigned long after = 0;
        unsigned char *data = nullptr;
        bool ewmh = false;
        if (XGetWindowProperty(d, DefaultRootWindow(d), supporting, 0, 1, False, XA_WINDOW, &type, &format, &count,
                               &after, &data) == Success &&
            data != nullptr) {
            ewmh = count == 1;
            XFree(data);
        }
        ready = XGetSelectionOwner(d, wm_s0) != 0 && ewmh;
        if (!ready) {
            usleep(100 * 1000);
        }
    }
    XCloseDisplay(d);
    usleep(500 * 1000); // let it finish setting up
    return ready;
}

vx_irect on_screen(const vx_irect &client, const vx_rect &logical, float scale) {
    return vx_irect{client.x + static_cast<int>(std::lround(logical.x * scale)),
                    client.y + static_cast<int>(std::lround(logical.y * scale)),
                    static_cast<int>(std::lround(logical.width * scale)),
                    static_cast<int>(std::lround(logical.height * scale))};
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
    const bool decorated = argc > 2 && std::strcmp(argv[2], "--decorated") == 0;
    setenv("VEXEL_WINDOW_BACKEND", "x11", 1);
    if (!wait_for_wm()) {
        std::puts("FAIL  the window manager did not start within 15 s");
        return 1;
    }
    const char *kName = "VexelUI a11y test";

    App app;
    vx_window_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.title = kName;
    desc.width = 400;
    desc.height = 240;
    desc.flags = VX_WINDOW_HIDDEN | (decorated ? 0U : static_cast<uint32_t>(VX_WINDOW_BORDERLESS));
    desc.chrome = decorated ? VX_CHROME_NATIVE : VX_CHROME_NONE;
    if (vx_window_create(&desc, &app.window) != VX_OK) {
        std::puts("FAIL  vx_window_create");
        return 1;
    }
    const float scale = vx_window_get_dpi_scale(app.window);
    std::printf("NOTE  scale %.2f, %s window\n", static_cast<double>(scale),
                decorated ? "decorated (window manager frame)" : "borderless");
    vx_canvas_desc cdesc{};
    cdesc.struct_size = sizeof(cdesc);
    cdesc.backend = VX_RENDER_BACKEND_AUTO;
    vx_window_get_surface(app.window, &cdesc.surface);
    if (vx_canvas_create(&cdesc, &app.canvas) != VX_OK) {
        std::puts("FAIL  vx_canvas_create");
        return 1;
    }
    vx_window_set_event_callback(app.window, App::on_event, &app);

    vx_a11y_tree_create(&app.tree);
    vx_a11y_tree *tree = app.tree;
    vx_a11y_node *root = vx_a11y_tree_root(tree);
    vx_a11y_node_set_label(root, kName);
    vx_a11y_node *button = nullptr;
    vx_a11y_node_add_child(root, VX_A11Y_ROLE_BUTTON, &button);
    vx_a11y_node_set_label(button, "Save changes");
    vx_a11y_node_set_bounds(button, &kButtonRect);
    vx_a11y_node_set_state(button, VX_A11Y_STATE_FOCUSABLE);
    vx_a11y_node_add_action(button, VX_A11Y_ACTION_CLICK);
    vx_a11y_node *box = nullptr;
    vx_a11y_node_add_child(root, VX_A11Y_ROLE_CHECKBOX, &box);
    vx_a11y_node_set_label(box, "Wrap lines");
    vx_a11y_node_set_state(box, VX_A11Y_STATE_FOCUSABLE | VX_A11Y_STATE_CHECKED);
    vx_a11y_node_set_bounds(box, &kBoxRect);
    vx_a11y_node *entry = nullptr;
    vx_a11y_node_add_child(root, VX_A11Y_ROLE_TEXT_INPUT, &entry);
    vx_a11y_node_set_label(entry, "Search");
    vx_a11y_node_set_description(entry, "Find in document");
    vx_a11y_node_set_value(entry, "\xE4\xBD\xA0\xE5\xA5\xBD world");
    vx_a11y_node_set_bounds(entry, &kEntryRect);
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
    run.bounds = kRunRect;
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
    // Lets the client move the window; its description tells the client
    // where things are drawn (measured below).
    vx_a11y_node *mover = nullptr;
    vx_a11y_node_add_child(root, VX_A11Y_ROLE_BUTTON, &mover);
    vx_a11y_node_set_label(mover, "Move window");
    vx_a11y_node_set_bounds(mover, &kMoveRect);
    vx_a11y_node_add_action(mover, VX_A11Y_ACTION_CLICK);
    vx_a11y_tree_set_focus(tree, vx_a11y_node_get_id(button));

    Actions actions;
    actions.move_button = vx_a11y_node_get_id(mover);
    vx_a11y_tree_set_action_handler(tree, on_action, &actions);
    const int threads_before = thread_count();

    vx_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    vx_window_get_surface(app.window, &surface);
    check(vx_a11y_tree_attach(tree, &surface) == VX_OK, "attach to the X11 window (AT-SPI adapter)");
    check(vx_a11y_tree_attach(tree, &surface) == VX_ERROR_ALREADY_EXISTS, "second attach is refused");
    vx_irect client{};
    vx_irect frame{};
    check(vx_window_get_screen_bounds(app.window, &client, &frame) == VX_OK,
          "vx_window_get_screen_bounds knows the position on X11 (" + rect_text(client) + ")");
    app.publish_window_bounds(); // then on every VX_EVENT_MOVE
    vx_window_show(app.window);
    vx_a11y_tree_set_window_focused(tree, true);

    Display *dpy = static_cast<Display *>(surface.native_display);
    const auto xid = static_cast<Window>(reinterpret_cast<uintptr_t>(surface.native_window));
    Observer observer(xid);
    if (!observer.ok()) {
        std::puts("FAIL  second X connection");
        return 1;
    }

    // Moves the window, waits until the window manager (if any) has placed
    // it and vexel-window has caught up, repaints, then checks what is
    // drawn and tells the client through the mover's description.
    int moved = 0;
    vx_irect last_client{-1, -1, 0, 0};
    const auto move_to = [&](int index) -> bool {
        const int x = kTargets[index][0];
        const int y = kTargets[index][1];
        const int events_before = app.moves;
        XMoveWindow(dpy, xid, x, y);
        XFlush(dpy);
        vx_irect seen{};
        vx_irect lib_client{};
        vx_irect lib_frame{};
        bool settled = false;
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < until && !settled) {
            vx_wait_events(20);
            seen = observer.client();
            const vx_irect seen_frame = observer.frame();
            vx_window_get_screen_bounds(app.window, &lib_client, &lib_frame);
            // Placed (a window manager puts the frame's corner at the
            // requested point: NorthWest gravity) and caught up with.
            settled = seen_frame.x == x && seen_frame.y == y && !same(seen, last_client) &&
                      same(seen, lib_client) && same(seen_frame, lib_frame) && app.moves > events_before;
        }
        const std::string w = " (move " + std::to_string(index) + ")";
        check(settled, "VX_EVENT_MOVE and vx_window_get_screen_bounds follow the window: client " +
                           rect_text(lib_client) + " frame " + rect_text(lib_frame) + ", X says client " +
                           rect_text(seen) + " frame " + rect_text(observer.frame()) + w);
        if (!decorated) {
            check(same(lib_client, lib_frame), "borderless: frame equals the client area" + w);
        } else {
            check(lib_frame.width > lib_client.width || lib_frame.height > lib_client.height,
                  "decorated: the frame is larger than the client area" + w);
        }
        last_client = seen;
        // Repaint and let the X server show it.
        const int painted = app.paints;
        vx_window_invalidate_rect(app.window, nullptr);
        const auto paint_until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (app.paints == painted && std::chrono::steady_clock::now() < paint_until) {
            vx_wait_events(20);
        }
        XSync(dpy, False);
        const vx_irect button_px = on_screen(seen, kButtonRect, scale);
        const vx_irect run_px = on_screen(seen, kRunRect, scale);
        check(observer.drawn(button_px, kButtonColor), "the button is drawn at " + rect_text(button_px) + w);
        check(observer.drawn(run_px, kRunColor), "the text run is drawn at " + rect_text(run_px) + w);
        // Tell the client where to look: the measured client and frame.
        const vx_irect f = observer.frame();
        char text[160];
        std::snprintf(text, sizeof(text), "client %d %d %d %d frame %d %d %d %d scale %.3f", seen.x, seen.y,
                      seen.width, seen.height, f.x, f.y, f.width, f.height, static_cast<double>(scale));
        vx_a11y_node_set_description(mover, text);
        ++moved;
        vx_a11y_node_set_label(mover, ("Moved " + std::to_string(moved)).c_str());
        vx_a11y_tree_publish(tree);
        return settled;
    };
    // Wait for the map (and a window manager's frame), then the first move.
    const bool expect_frame = std::getenv("VEXEL_TEST_EXPECT_WM") != nullptr;
    const auto map_until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while ((app.paints == 0 || (expect_frame && !observer.framed())) &&
           std::chrono::steady_clock::now() < map_until) {
        vx_wait_events(20);
    }
    if (expect_frame) {
        check(observer.framed(), "the window manager reparented the window into its frame");
    }
    move_to(0);

    // Run the AT-SPI client while this thread keeps the loop going.
    // atspi_check.py <window name> <positions>: it checks the extents at
    // each of the `positions` places, moving the window in between.
    const std::string script = argv[1];
    const std::string positions = std::to_string(kTargetCount);
    const char *child_argv[] = {
        "sh", "-c",
        "for p in python3 python3.12 /usr/bin/python3; do "
        "\"$p\" -I -c 'import pyatspi' 2>/dev/null && exec \"$p\" -I \"$0\" \"$@\"; done; "
        "echo 'SKIP  no python3 with pyatspi (apt install python3-pyatspi)'; exit 77",
        script.c_str(), kName, positions.c_str(), nullptr};
    pid_t pid = 0;
    if (posix_spawnp(&pid, "sh", nullptr, nullptr, const_cast<char *const *>(child_argv), environ) != 0) {
        std::puts("FAIL  could not start the AT-SPI client");
        return 1;
    }
    int status = 0;
    bool renamed = false;
    int handled_moves = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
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
        if (actions.moves.load() > handled_moves && moved < kTargetCount) {
            ++handled_moves;
            move_to(moved);
        }
        vx_a11y_tree_publish(tree);
    }
    const int client_rc = WIFEXITED(status) ? WEXITSTATUS(status) : 99;
    if (client_rc == 77) {
        vx_a11y_tree_destroy(tree);
        vx_canvas_destroy(app.canvas);
        vx_window_destroy(app.window);
        return 77;
    }
    check(client_rc == 0, "AT-SPI client checks (" + std::to_string(client_rc) + " failed)");
    check(moved == kTargetCount, "the client moved the window " + std::to_string(moved - 1) + " time(s)");
    check(actions.clicks.load() == 1 && actions.target.load() == vx_a11y_node_get_id(button),
          "click action reached the handler for the button");
    check(vx_a11y_tree_is_active(tree), "adapter reports an active assistive technology");
    check(vx_a11y_tree_pending_count(tree) == 0, "nothing left to publish");
    check(!app.failed, "canvas frames succeeded");

    // Idle budget with the adapter attached and AT-SPI enabled: the event
    // loop blocks, AccessKit's thread must not poll, and nothing tracks the
    // window's position while it does not move.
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
    vx_canvas_destroy(app.canvas);
    vx_window_destroy(app.window);
    std::printf("%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
