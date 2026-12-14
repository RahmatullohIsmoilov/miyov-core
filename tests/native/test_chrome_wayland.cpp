// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Wayland part of the native chrome tests, run under a real compositor.
// tests/native/wayland_session.sh starts one headless and runs this:
//
//   sway (wlroots): two outputs, HEADLESS-1 at scale 1 and HEADLESS-2 at
//     1.5, fractional-scale-v1, xdg-decoration and screencopy. The test
//     moves the window between the outputs and changes an output's scale
//     live (swaymsg), and after every change checks: the scale, the logical
//     size kept, the physical size, the pixels on screen (grim), and that
//     input lands where the chrome is drawn (title-bar drag moves, right
//     edge resizes, red light closes). A wlr virtual pointer presses and
//     moves (the real input path, so sway itself moves and resizes the
//     window); sway's seat cursor command only places the pointer.
//   weston: no xdg-decoration (client-side decorations assumed), integer
//     output scale only (--scale); checks the scale, the sizes and that no
//     system frame is reported. Input and screenshots are not available.
//
// Mode by environment: VEXEL_TEST_SWAYSOCK (sway IPC socket) selects sway;
// otherwise VEXEL_TEST_EXPECT_SCALE gives the weston output scale. Exits 77
// (skipped) without a Wayland display.

#include "native_harness.hpp"

#include <wayland-client.h>

#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using namespace vx_native;

namespace {

std::string run(const std::string &cmd) {
    std::string out;
    FILE *p = popen(cmd.c_str(), "r");
    if (p == nullptr) {
        return out;
    }
    char buf[4096];
    size_t n = 0;
    while ((n = fread(buf, 1, sizeof(buf), p)) > 0) {
        out.append(buf, n);
    }
    pclose(p);
    return out;
}

std::string env(const char *name) {
    const char *v = std::getenv(name); // NOLINT(concurrency-mt-unsafe): read once at start-up
    return v != nullptr ? v : "";
}

// ---- sway control ---------------------------------------------------------------

class Sway {
  public:
    explicit Sway(std::string socket) : socket_(std::move(socket)) {}

    void cmd(const std::string &command) const { run("swaymsg -s '" + socket_ + "' '" + command + "' >/dev/null 2>&1"); }

    struct Placement {
        bool found = false;
        std::string output;
        int x = 0; // layout (logical) coordinates
        int y = 0;
        int width = 0;
        int height = 0;
    };

    // Where sway has the test window, from get_tree.
    Placement window() const {
        std::string tree = run("swaymsg -s '" + socket_ + "' -t get_tree");
        tree.erase(std::remove_if(tree.begin(), tree.end(), [](char c) { return c == ' ' || c == '\n'; }),
                   tree.end());
        Placement p;
        const size_t at = tree.find("\"app_id\":\"dev.vexelui.app\"");
        if (at == std::string::npos) {
            return p;
        }
        const size_t rect = tree.rfind("\"rect\":{", at);
        const size_t out = tree.rfind("\"type\":\"output\"", at);
        if (rect == std::string::npos || out == std::string::npos) {
            return p;
        }
        auto number = [&](const char *key, size_t from) {
            const size_t k = tree.find(key, from);
            return k == std::string::npos ? 0 : std::atoi(tree.c_str() + k + std::strlen(key));
        };
        p.x = number("\"x\":", rect);
        p.y = number("\"y\":", rect);
        p.width = number("\"width\":", rect);
        p.height = number("\"height\":", rect);
        const size_t name = tree.find("\"name\":\"", out);
        if (name != std::string::npos) {
            const size_t start = name + 8;
            p.output = tree.substr(start, tree.find('"', start) - start);
        }
        p.found = true;
        return p;
    }

    // Top-left of an output in layout coordinates.
    void output_origin(const std::string &output, int &x, int &y) const {
        std::string outs = run("swaymsg -s '" + socket_ + "' -t get_outputs");
        outs.erase(std::remove_if(outs.begin(), outs.end(), [](char c) { return c == ' ' || c == '\n'; }),
                   outs.end());
        x = 0;
        y = 0;
        const size_t at = outs.find("\"name\":\"" + output + "\"");
        if (at == std::string::npos) {
            return;
        }
        const size_t rect = outs.rfind("\"rect\":{", at); // the rect of this output comes before its name
        if (rect == std::string::npos) {
            return;
        }
        auto number = [&](const char *key) {
            const size_t k = outs.find(key, rect);
            return k == std::string::npos ? 0 : std::atoi(outs.c_str() + k + std::strlen(key));
        };
        x = number("\"x\":");
        y = number("\"y\":");
    }

    // Seat cursor: layout coordinates, button 1.
    void cursor_to(int x, int y) const { cmd("seat seat0 cursor set " + std::to_string(x) + " " + std::to_string(y)); }

  private:
    std::string socket_;
};

// A screenshot of one output (grim, PPM), physical pixels.
struct Shot {
    int width = 0;
    int height = 0;
    std::vector<unsigned char> rgb;

    static Shot of(const std::string &output) {
        Shot s;
        const std::string data = run("grim -t ppm -o '" + output + "' - 2>/dev/null");
        // P6\n<w> <h>\n255\n<rgb...>
        int w = 0;
        int h = 0;
        int max = 0;
        int consumed = 0;
        if (std::sscanf(data.c_str(), "P6 %d %d %d%n", &w, &h, &max, &consumed) == 3 && max == 255) {
            const size_t start = static_cast<size_t>(consumed) + 1;
            const size_t need = static_cast<size_t>(w) * static_cast<size_t>(h) * 3U;
            if (data.size() >= start + need) {
                s.width = w;
                s.height = h;
                s.rgb.assign(data.begin() + static_cast<std::ptrdiff_t>(start),
                             data.begin() + static_cast<std::ptrdiff_t>(start + need));
            }
        }
        return s;
    }

    Rgb at(int x, int y) const {
        if (x < 0 || y < 0 || x >= width || y >= height) {
            return Rgb{-1, -1, -1};
        }
        const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 3U;
        return Rgb{rgb[i], rgb[i + 1], rgb[i + 2]};
    }
};

// A wlr virtual pointer on our own connection: gives sway's seat a pointer
// device, so wl_pointer reaches clients and the seat cursor commands work.
class VirtualPointer {
  public:
    bool open() {
        display_ = wl_display_connect(nullptr);
        if (display_ == nullptr) {
            return false;
        }
        registry_ = wl_display_get_registry(display_);
        static const wl_registry_listener listener = {
            .global =
                [](void *data, wl_registry *r, uint32_t name, const char *iface, uint32_t) {
                    auto *self = static_cast<VirtualPointer *>(data);
                    if (std::strcmp(iface, zwlr_virtual_pointer_manager_v1_interface.name) == 0) {
                        self->manager_ = static_cast<zwlr_virtual_pointer_manager_v1 *>(
                            wl_registry_bind(r, name, &zwlr_virtual_pointer_manager_v1_interface, 1));
                    } else if (std::strcmp(iface, wl_seat_interface.name) == 0 && self->seat_ == nullptr) {
                        self->seat_ = static_cast<wl_seat *>(wl_registry_bind(r, name, &wl_seat_interface, 1));
                    }
                },
            .global_remove = [](void *, wl_registry *, uint32_t) {},
        };
        wl_registry_add_listener(registry_, &listener, this);
        wl_display_roundtrip(display_);
        if (manager_ == nullptr) {
            return false;
        }
        pointer_ = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(manager_, seat_);
        wl_display_roundtrip(display_);
        return pointer_ != nullptr;
    }

    // Real input path (sway's seat operations see it, so the compositor's
    // interactive move and resize follow), unlike the IPC cursor commands.
    void button(bool down) {
        zwlr_virtual_pointer_v1_button(pointer_, now_ms(), 0x110 /* BTN_LEFT */,
                                       down ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED);
        zwlr_virtual_pointer_v1_frame(pointer_);
        wl_display_roundtrip(display_);
    }
    void motion(int dx, int dy) {
        zwlr_virtual_pointer_v1_motion(pointer_, now_ms(), wl_fixed_from_int(dx), wl_fixed_from_int(dy));
        zwlr_virtual_pointer_v1_frame(pointer_);
        wl_display_roundtrip(display_);
    }

    ~VirtualPointer() {
        if (pointer_ != nullptr) {
            zwlr_virtual_pointer_v1_destroy(pointer_);
        }
        if (manager_ != nullptr) {
            zwlr_virtual_pointer_manager_v1_destroy(manager_);
        }
        if (seat_ != nullptr) {
            wl_seat_destroy(seat_);
        }
        if (registry_ != nullptr) {
            wl_registry_destroy(registry_);
        }
        if (display_ != nullptr) {
            wl_display_disconnect(display_);
        }
    }

  private:
    static uint32_t now_ms() {
        return static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch())
                                         .count());
    }

    wl_display *display_ = nullptr;
    wl_registry *registry_ = nullptr;
    wl_seat *seat_ = nullptr;
    zwlr_virtual_pointer_manager_v1 *manager_ = nullptr;
    zwlr_virtual_pointer_v1 *pointer_ = nullptr;
};

bool near(int a, int b, int tolerance) { return std::abs(a - b) <= tolerance; }

// Wayland hides window positions from clients by design: the call says
// so instead of inventing one, and no VX_EVENT_MOVE is sent (AT-SPI
// positions then stay window-relative, as with GTK 4).
void check_position_unknown(Report &report, const App &app) {
    vx_irect client{1, 2, 3, 4};
    vx_irect frame{1, 2, 3, 4};
    const vx_result r = vx_window_get_screen_bounds(app.window, &client, &frame);
    report.check(r == VX_ERROR_UNSUPPORTED && client.x == 0 && client.y == 0 && client.width == 0 &&
                     client.height == 0 && frame.x == 0 && frame.y == 0 && frame.width == 0 && frame.height == 0,
                 std::string("screen position reported as unknown (") + vx_result_string(r) + ", zeroed)");
    report.check(app.moves == 0, "no VX_EVENT_MOVE on Wayland");
}

int sway_test(const std::string &socket) {
    Report report;
    Sway sway(socket);
    VirtualPointer pointer;
    report.check(pointer.open(), "virtual pointer gives the seat a pointer device");
    App app;
    if (!app.open()) {
        std::puts("FAIL  could not open window and canvas");
        return 1;
    }
    report.check(std::strcmp(vx_window_backend_name(), "wayland") == 0, "window backend is wayland");
    app.pump(600);
    report.check(!vx_window_has_system_frame(app.window),
                 "sway honors the client-side decoration request (no system frame)");

    auto place = [&](const std::string &output) {
        int ox = 0;
        int oy = 0;
        sway.output_origin(output, ox, oy);
        sway.cmd("[app_id=\"dev.vexelui.app\"] move absolute position " + std::to_string(ox + 100) + " " +
                 std::to_string(oy + 100));
        app.pump(600);
    };

    auto verify = [&](const std::string &output, float expect, const std::string &when) {
        const std::string w = " (" + when + ")";
        int32_t lw = 0;
        int32_t lh = 0;
        vx_window_get_size(app.window, &lw, &lh);
        place(output);
        Sway::Placement p = sway.window();
        report.check(p.found && p.output == output, "window is on " + output + " (sway: " + p.output + ")" + w);
        const float sc = app.scale();
        report.check(std::fabs(sc - expect) < 0.01f,
                     fmt("scale %.2f (got %.2f)", static_cast<double>(expect), static_cast<double>(sc)) + w);
        int32_t nw = 0;
        int32_t nh = 0;
        int32_t pw = 0;
        int32_t ph = 0;
        vx_window_get_size(app.window, &nw, &nh);
        vx_window_get_pixel_size(app.window, &pw, &ph);
        report.check(nw == lw && nh == lh && p.width == lw && p.height == lh,
                     fmt("logical size kept at %.0fx%.0f (window %.0fx%.0f, ", lw, lh, nw, nh) +
                         fmt("sway %.0fx%.0f)", p.width, p.height) + w);
        report.check(near(pw, static_cast<int>(std::lround(static_cast<float>(lw) * expect)), 1) &&
                         near(ph, static_cast<int>(std::lround(static_cast<float>(lh) * expect)), 1),
                     fmt("buffer is %.0fx%.0f px", std::lround(static_cast<float>(lw) * expect),
                         std::lround(static_cast<float>(lh) * expect)) +
                         fmt(" (got %.0fx%.0f)", pw, ph) + w);

        // Pixels on the output (physical = output-local logical x scale).
        int ox = 0;
        int oy = 0;
        sway.output_origin(output, ox, oy);
        const Shot shot = Shot::of(output);
        auto phys = [&](float local) { return static_cast<int>(std::lround(local * expect)); };
        const int wx = p.x - ox;
        const int wy = p.y - oy;
        const Rgb side = shot.at(phys(static_cast<float>(wx) + kSidebarWidth / 2.0f), phys(static_cast<float>(wy + lh / 2)));
        const Rgb content = shot.at(phys(static_cast<float>(wx + lw) - 40.0f), phys(static_cast<float>(wy + lh) - 40.0f));
        report.check(shot.width > 0 && near_color(side, kSidebar) && near_color(content, kContent),
                     fmt("screenshot %.0fx%.0f: sidebar and content pixels where they are drawn", shot.width,
                         shot.height) + w);

        // Input at this scale: the title bar moves the window...
        const int sx = p.x + 400;
        const int sy = p.y + static_cast<int>(kTitleBarHeight / 2.0f);
        sway.cursor_to(sx, sy);
        app.pump(100);
        pointer.button(true);
        app.pump(150);
        for (int i = 1; i <= 6; ++i) {
            pointer.motion(10, 5);
            app.pump(40);
        }
        pointer.button(false);
        app.pump(300);
        const Sway::Placement moved = sway.window();
        report.check(near(moved.x - p.x, 60, 3) && near(moved.y - p.y, 30, 3) && moved.width == p.width,
                     fmt("title bar drag moves the window by (60,30) (got %.0f,%.0f)", moved.x - p.x,
                         moved.y - p.y) + w);
        // ...and the right edge resizes it.
        const int ex = moved.x + moved.width - 1 - static_cast<int>(kResizeBorder / 2.0f);
        const int ey = moved.y + moved.height / 2;
        sway.cursor_to(ex, ey);
        app.pump(100);
        pointer.button(true);
        app.pump(150);
        for (int i = 1; i <= 5; ++i) {
            pointer.motion(8, 0);
            app.pump(40);
        }
        pointer.button(false);
        app.pump(400);
        const Sway::Placement wider = sway.window();
        int32_t rw = 0;
        int32_t rh = 0;
        vx_window_get_size(app.window, &rw, &rh);
        report.check(near(wider.width - moved.width, 40, 3) && rw == wider.width && rh == lh,
                     fmt("right edge resizes by 40 (sway %.0f, window %.0f logical)", wider.width - moved.width,
                         rw - lw) + w);
        sway.cursor_to(0, 0);
        app.pump(100);
        report.check(!app.failed, "no rendering errors" + w);
    };

    verify("HEADLESS-1", 1.0f, "output at scale 1");
    verify("HEADLESS-2", 1.5f, "moved to the output at scale 1.5");
    sway.cmd("output HEADLESS-2 scale 2");
    app.pump(600);
    verify("HEADLESS-2", 2.0f, "that output's scale changed live to 2");
    sway.cmd("output HEADLESS-2 scale 1.5");
    verify("HEADLESS-1", 1.0f, "moved back to the output at scale 1");

    // Close through the red light (hit test once more).
    const Sway::Placement p = sway.window();
    const vx_rect red = App::light_rect(0);
    sway.cursor_to(p.x + static_cast<int>(red.x + red.width / 2.0f), p.y + static_cast<int>(red.y + red.height / 2.0f));
    app.pump(100);
    pointer.button(true);
    app.pump(80);
    pointer.button(false);
    app.pump(300);
    report.check(app.close_requested, "red traffic light requests close");
    check_position_unknown(report, app); // also after sway moved it between outputs
    app.close();
    return report.finish();
}

int weston_test(float expect) {
    Report report;
    App app;
    if (!app.open()) {
        std::puts("FAIL  could not open window and canvas");
        return 1;
    }
    report.check(std::strcmp(vx_window_backend_name(), "wayland") == 0, "window backend is wayland");
    app.pump(800);
    check_position_unknown(report, app);
    report.check(!vx_window_has_system_frame(app.window),
                 "no xdg-decoration: client-side decorations, no system frame reported");
    int32_t lw = 0;
    int32_t lh = 0;
    int32_t pw = 0;
    int32_t ph = 0;
    vx_window_get_size(app.window, &lw, &lh);
    vx_window_get_pixel_size(app.window, &pw, &ph);
    const float sc = app.scale();
    report.check(std::fabs(sc - expect) < 0.01f,
                 fmt("scale %.2f from the output (got %.2f)", static_cast<double>(expect), static_cast<double>(sc)));
    report.check(lw == kWidth && lh == kHeight, fmt("logical size 800x500 (got %.0fx%.0f)", lw, lh));
    report.check(near(pw, static_cast<int>(std::lround(static_cast<float>(kWidth) * expect)), 1) &&
                     near(ph, static_cast<int>(std::lround(static_cast<float>(kHeight) * expect)), 1),
                 fmt("buffer is logical x scale (got %.0fx%.0f)", pw, ph));
    report.check(app.paints > 0 && !app.failed, "painted without rendering errors");
    app.close();
    return report.finish();
}

} // namespace

int main() {
    if (env("VEXEL_TEST_PRIVATE_DISPLAY") != "1" && env("VEXEL_TEST_ALLOW_LIVE_DISPLAY") != "1") {
        std::puts("SKIP  this test drives its own compositor: ctest --preset linux-native\n"
                  "      (or: sh tests/native/wayland_session.sh sway <this test>).\n"
                  "      Set VEXEL_TEST_ALLOW_LIVE_DISPLAY=1 to run it on $WAYLAND_DISPLAY anyway.");
        return 77;
    }
    if (env("WAYLAND_DISPLAY").empty()) {
        std::puts("SKIP  no Wayland display");
        return 77;
    }
    const std::string sock = env("VEXEL_TEST_SWAYSOCK");
    if (!sock.empty()) {
        return sway_test(sock);
    }
    const std::string expect = env("VEXEL_TEST_EXPECT_SCALE");
    return weston_test(expect.empty() ? 1.0f : std::strtof(expect.c_str(), nullptr));
}
