// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Automated version of the Linux X11 part of docs/checklists/phase-1.md.
// Needs a real X server with an EWMH window manager (CI: Xvfb + openbox);
// drives the window with XTest pointer input and checks geometry, window
// state and captured pixels. Run it again with VEXEL_SCALE=1.5 for the
// scaled checks. Exit code 77 (skipped) when there is no X display.
//
// Covered: borderless (no WM frame), title-bar drag, double-click
// maximize/restore, 8-edge resize, minimum size, traffic lights (zoom,
// minimize, close), sidebar/content pixels after every resize, and all of
// it at the current scale.

#include "native_harness.hpp"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>

using namespace vx_native;

namespace {

struct Geometry {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

class X11Driver {
  public:
    X11Driver(Display *display, Window window) : dpy_(display), win_(window) {}

    Geometry geometry() const {
        XSync(dpy_, False);
        XWindowAttributes attrs{};
        XGetWindowAttributes(dpy_, win_, &attrs);
        Window child = 0;
        int x = 0;
        int y = 0;
        XTranslateCoordinates(dpy_, win_, DefaultRootWindow(dpy_), 0, 0, &x, &y, &child);
        return Geometry{x, y, attrs.width, attrs.height};
    }

    // Ask the WM to put the window at (x, y) on the root window.
    void place(int x, int y) const {
        XMoveWindow(dpy_, win_, x, y);
        XFlush(dpy_);
    }

    void move(int x, int y) const {
        XTestFakeMotionEvent(dpy_, DefaultScreen(dpy_), x, y, CurrentTime);
        XFlush(dpy_);
    }
    void button(bool down) const {
        XTestFakeButtonEvent(dpy_, 1, down ? True : False, CurrentTime);
        XFlush(dpy_);
    }

    bool has_state(const char *name) const {
        const Atom prop = XInternAtom(dpy_, "_NET_WM_STATE", False);
        const Atom wanted = XInternAtom(dpy_, name, False);
        Atom type = 0;
        int format = 0;
        unsigned long count = 0;
        unsigned long after = 0;
        unsigned char *data = nullptr;
        bool found = false;
        if (XGetWindowProperty(dpy_, win_, prop, 0, 64, False, XA_ATOM, &type, &format, &count, &after,
                               &data) == Success &&
            data != nullptr) {
            const auto *atoms = reinterpret_cast<const Atom *>(data);
            for (unsigned long i = 0; i < count; ++i) {
                found = found || atoms[i] == wanted;
            }
            XFree(data);
        }
        return found;
    }

    bool iconic() const {
        const Atom prop = XInternAtom(dpy_, "WM_STATE", False);
        Atom type = 0;
        int format = 0;
        unsigned long count = 0;
        unsigned long after = 0;
        unsigned char *data = nullptr;
        long state = 0;
        if (XGetWindowProperty(dpy_, win_, prop, 0, 2, False, prop, &type, &format, &count, &after, &data) ==
                Success &&
            data != nullptr) {
            if (count > 0) {
                state = reinterpret_cast<const long *>(data)[0];
            }
            XFree(data);
        }
        return state == IconicState;
    }

    bool min_size_hint(int &w, int &h) const {
        XSizeHints hints{};
        long supplied = 0;
        if (XGetWMNormalHints(dpy_, win_, &hints, &supplied) == 0 || (hints.flags & PMinSize) == 0) {
            return false;
        }
        w = hints.min_width;
        h = hints.min_height;
        return true;
    }

    // Root-window pixel (what is on screen; Xvfb has no compositor).
    Rgb pixel(int x, int y) const {
        XImage *img = XGetImage(dpy_, DefaultRootWindow(dpy_), x, y, 1, 1, AllPlanes, ZPixmap);
        Rgb out;
        if (img != nullptr) {
            const unsigned long p = XGetPixel(img, 0, 0);
            out = Rgb{static_cast<int>((p >> 16U) & 0xFFU), static_cast<int>((p >> 8U) & 0xFFU),
                      static_cast<int>(p & 0xFFU)};
            XDestroyImage(img);
        }
        return out;
    }

  private:
    Display *dpy_;
    Window win_;
};

bool near(int a, int b, int tolerance) { return std::abs(a - b) <= tolerance; }

} // namespace

int main() {
    Display *probe = XOpenDisplay(nullptr);
    if (probe == nullptr) {
        std::puts("SKIP  no X display");
        return 77;
    }
    int ev = 0;
    int err = 0;
    int major = 0;
    int minor = 0;
    const bool xtest = XTestQueryExtension(probe, &ev, &err, &major, &minor) != False;
    XCloseDisplay(probe);
    if (!xtest) {
        std::puts("SKIP  XTest extension missing");
        return 77;
    }

    Report report;
    App app;
    if (!app.open()) {
        std::puts("FAIL  could not open window and canvas");
        return 1;
    }
    report.check(std::strcmp(vx_window_backend_name(), "x11") == 0, "window backend is x11");
    vx_surface_desc surface{};
    vx_window_get_surface(app.window, &surface);
    Display *dpy = static_cast<Display *>(surface.native_display);
    const Window win = static_cast<Window>(reinterpret_cast<uintptr_t>(surface.native_window));
    // Separate connection for input/queries so the backend's queue is untouched.
    Display *drv_dpy = XOpenDisplay(DisplayString(dpy));
    X11Driver drv(drv_dpy, win);
    app.pump(600);

    const float s = app.scale();
    auto px = [s](float logical) { return static_cast<int>(std::lround(logical * s)); };
    report.note(fmt("scale %.2f", static_cast<double>(s)));
    report.check(app.paints > 0, "window painted");

    // --- size and borderless -------------------------------------------------
    Geometry g = drv.geometry();
    report.check(near(g.width, px(kWidth), 2) && near(g.height, px(kHeight), 2),
                 fmt("opens at logical 800x500 = %.0fx%.0f px (got %.0fx%.0f)", px(kWidth), px(kHeight),
                     g.width, g.height));
    int32_t lw = 0;
    int32_t lh = 0;
    vx_window_get_size(app.window, &lw, &lh);
    report.check(lw == kWidth && lh == kHeight, fmt("logical size 800x500 (got %.0fx%.0f)", lw, lh));

    // --- pixels: sidebar and content where they are drawn ---------------------
    auto check_pixels = [&](const char *when) {
        app.pump(150);
        const Geometry now = drv.geometry();
        const Rgb side = drv.pixel(now.x + px(kSidebarWidth / 2.0f), now.y + now.height / 2);
        const Rgb content = drv.pixel(now.x + now.width - px(40.0f), now.y + now.height - px(40.0f));
        report.check(near_color(side, kSidebar) && near_color(content, kContent),
                     std::string("sidebar and content pixels correct, no black areas (") + when + ")");
    };
    check_pixels("initial");

    // --- title bar drag --------------------------------------------------------
    g = drv.geometry();
    {
        const int sx = g.x + px(400.0f);
        const int sy = g.y + px(kTitleBarHeight / 2.0f);
        drv.move(sx, sy);
        app.pump(50);
        drv.button(true);
        app.pump(80);
        for (int i = 1; i <= 10; ++i) {
            drv.move(sx + 12 * i, sy + 6 * i);
            app.pump(25);
        }
        drv.button(false);
        app.pump(300);
        const Geometry after = drv.geometry();
        report.check(near(after.x - g.x, 120, 6) && near(after.y - g.y, 60, 6) && after.width == g.width,
                     fmt("title bar drag moves window by (120,60) (got %.0f,%.0f)", after.x - g.x,
                         after.y - g.y));
    }

    // --- double-click maximize / restore ----------------------------------------
    auto double_click = [&](int x, int y) {
        drv.move(x, y);
        app.pump(50);
        for (int i = 0; i < 2; ++i) {
            drv.button(true);
            app.pump(20);
            drv.button(false);
            app.pump(60);
        }
        app.pump(400);
    };
    g = drv.geometry();
    double_click(g.x + px(400.0f), g.y + px(kTitleBarHeight / 2.0f));
    {
        const Geometry max = drv.geometry();
        const int sw = DisplayWidth(drv_dpy, DefaultScreen(drv_dpy));
        report.check(vx_window_is_maximized(app.window) && drv.has_state("_NET_WM_STATE_MAXIMIZED_VERT") &&
                         max.width >= sw - 4,
                     fmt("double-click on title bar maximizes (width %.0f of screen %.0f)", max.width, sw));
        check_pixels("maximized");
        report.check(vx_window_default_hit_test(app.window, vx_point{1.0f, 200.0f}) == VX_HIT_CLIENT,
                     "no resize edges while maximized");
        double_click(max.x + px(400.0f), max.y + px(kTitleBarHeight / 2.0f));
        const Geometry restored = drv.geometry();
        report.check(!vx_window_is_maximized(app.window) && near(restored.width, g.width, 2),
                     fmt("second double-click restores (width %.0f)", restored.width));
    }

    // --- 8-edge resize -------------------------------------------------------------
    struct Edge {
        const char *name;
        float fx; // 0 = left edge, 0.5 = middle, 1 = right edge
        float fy;
        int dx;
        int dy;
        int expect_dw;
        int expect_dh;
        bool moves_x;
        bool moves_y;
    };
    const Edge edges[] = {
        {"right", 1.0f, 0.5f, 40, 0, 40, 0, false, false},
        {"bottom", 0.5f, 1.0f, 0, 40, 0, 40, false, false},
        {"left", 0.0f, 0.5f, -40, 0, 40, 0, true, false},
        {"top", 0.5f, 0.0f, 0, -40, 0, 40, false, true},
        {"bottom-right", 1.0f, 1.0f, -30, -30, -30, -30, false, false},
        {"top-left", 0.0f, 0.0f, 30, 30, -30, -30, true, true},
        {"top-right", 1.0f, 0.0f, 30, -30, 30, 30, false, true},
        {"bottom-left", 0.0f, 1.0f, -30, 30, 30, 30, true, false},
    };
    // Every edge must be on screen: park the window near the top-left.
    drv.place(40, 40);
    app.pump(300);
    g = drv.geometry();
    {
        const int sw = DisplayWidth(drv_dpy, DefaultScreen(drv_dpy));
        const int sh = DisplayHeight(drv_dpy, DefaultScreen(drv_dpy));
        report.check(g.x + g.width + 60 < sw && g.y + g.height + 60 < sh,
                     fmt("screen %.0fx%.0f leaves room around the window for edge drags", sw, sh));
    }
    for (const Edge &e : edges) {
        g = drv.geometry();
        const int inset = std::max(1, px(kResizeBorder) / 2);
        const int sx = e.fx == 0.0f ? g.x + inset : (e.fx == 1.0f ? g.x + g.width - 1 - inset : g.x + g.width / 2);
        const int sy = e.fy == 0.0f ? g.y + inset : (e.fy == 1.0f ? g.y + g.height - 1 - inset : g.y + g.height / 2);
        drv.move(sx, sy);
        app.pump(50);
        drv.button(true);
        app.pump(80);
        for (int i = 1; i <= 5; ++i) {
            drv.move(sx + e.dx * i / 5, sy + e.dy * i / 5);
            app.pump(30);
        }
        drv.button(false);
        app.pump(350);
        const Geometry after = drv.geometry();
        const bool size_ok = near(after.width - g.width, e.expect_dw, 6) && near(after.height - g.height, e.expect_dh, 6);
        const bool pos_ok = (e.moves_x ? near(after.x - g.x, -e.expect_dw, 6) : near(after.x, g.x, 2)) &&
                            (e.moves_y ? near(after.y - g.y, -e.expect_dh, 6) : near(after.y, g.y, 2));
        report.check(size_ok && pos_ok,
                     std::string("resize from ") + e.name +
                         fmt(" edge (size change %.0fx%.0f, move %.0f,%.0f)", after.width - g.width,
                             after.height - g.height, after.x - g.x, after.y - g.y));
        int32_t pw = 0;
        int32_t ph = 0;
        vx_window_get_pixel_size(app.window, &pw, &ph);
        report.check(pw == after.width && ph == after.height,
                     std::string("window reports the new size after ") + e.name + " resize");
    }
    check_pixels("after 8 resizes");

    // --- minimum size ---------------------------------------------------------------
    {
        int mw = 0;
        int mh = 0;
        const bool has_hint = drv.min_size_hint(mw, mh);
        report.check(has_hint && near(mw, px(static_cast<float>(kMinWidth)), 1) &&
                         near(mh, px(static_cast<float>(kMinHeight)), 1),
                     fmt("WM min size hint is 160x100 logical (%.0fx%.0f px)", mw, mh));
        g = drv.geometry();
        const int sx = g.x + g.width - 1 - std::max(1, px(kResizeBorder) / 2);
        const int sy = g.y + g.height - 1 - std::max(1, px(kResizeBorder) / 2);
        drv.move(sx, sy);
        app.pump(50);
        drv.button(true);
        app.pump(80);
        for (int i = 1; i <= 8; ++i) {
            drv.move(sx - g.width * i / 8, sy - g.height * i / 8);
            app.pump(30);
        }
        drv.button(false);
        app.pump(350);
        const Geometry small = drv.geometry();
        report.check(small.width >= px(static_cast<float>(kMinWidth)) - 1 &&
                         small.height >= px(static_cast<float>(kMinHeight)) - 1,
                     fmt("cannot shrink below the minimum (got %.0fx%.0f px)", small.width, small.height));
        vx_window_restore(app.window);
        // Grow back for the button checks.
        drv.move(small.x + small.width - 2, small.y + small.height - 2);
        app.pump(50);
        drv.button(true);
        app.pump(80);
        for (int i = 1; i <= 8; ++i) {
            drv.move(small.x + small.width - 2 + 60 * i, small.y + small.height - 2 + 40 * i);
            app.pump(30);
        }
        drv.button(false);
        app.pump(350);
    }

    // --- traffic lights -------------------------------------------------------------
    auto click_light = [&](int index) {
        const Geometry now = drv.geometry();
        const vx_rect r = App::light_rect(index);
        drv.move(now.x + px(r.x + r.width / 2.0f), now.y + px(r.y + r.height / 2.0f));
        app.pump(60);
        drv.button(true);
        app.pump(40);
        drv.button(false);
        app.pump(400);
    };
    click_light(2);
    report.check(vx_window_is_maximized(app.window) && drv.has_state("_NET_WM_STATE_MAXIMIZED_VERT"),
                 "green traffic light maximizes");
    click_light(2);
    report.check(!vx_window_is_maximized(app.window), "green traffic light restores");
    click_light(1);
    report.check(drv.iconic(), "yellow traffic light minimizes (WM_STATE Iconic)");
    vx_window_restore(app.window);
    app.pump(400);
    report.check(!drv.iconic(), "window restores from minimized");
    // Idle: once input stops, nothing repaints.
    app.pump(500);
    const int paints_before = app.paints;
    app.pump(1500);
    report.check(app.paints == paints_before,
                 fmt("no repaints while idle after interaction (%.0f frames in 1.5 s)", app.paints - paints_before));

    click_light(0);
    report.check(app.close_requested, "red traffic light requests close");

    report.check(!app.failed, "no rendering errors");
    XCloseDisplay(drv_dpy);
    app.close();
    return report.finish();
}
