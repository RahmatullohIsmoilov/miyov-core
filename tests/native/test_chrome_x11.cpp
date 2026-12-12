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
//
// --scale-change: live scale changes the way desktops make them, with no
// VEXEL_SCALE: Xft.dpi in RESOURCE_MANAGER (KDE, xrdb), then an XSETTINGS
// manager's Xft/DPI (GNOME, Xfce, MATE, Cinnamon, LXQt), a change through
// it, the manager exiting, and back to 96 dpi. After each change: the
// logical size is kept, the X window has the new physical size, pixels are
// right, and input lands where the chrome is drawn (title-bar drag, green
// light, right-edge resize). Runs with or without a window manager (no
// EWMH: the backend's own move/resize fallback).

#include "native_harness.hpp"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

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

// ---- desktop settings, as a desktop would change them ------------------------

std::string read_resources(Display *d) {
    Atom type = 0;
    int format = 0;
    unsigned long count = 0;
    unsigned long after = 0;
    unsigned char *data = nullptr;
    std::string out;
    if (XGetWindowProperty(d, DefaultRootWindow(d), XInternAtom(d, "RESOURCE_MANAGER", False), 0, 1 << 20, False,
                           XA_STRING, &type, &format, &count, &after, &data) == Success &&
        data != nullptr) {
        out.assign(reinterpret_cast<const char *>(data), count);
        XFree(data);
    }
    return out;
}

void write_resources(Display *d, const std::string &text) {
    XChangeProperty(d, DefaultRootWindow(d), XInternAtom(d, "RESOURCE_MANAGER", False), XA_STRING, 8,
                    PropModeReplace, reinterpret_cast<const unsigned char *>(text.data()),
                    static_cast<int>(text.size()));
    XSync(d, False);
}

// What xrdb -merge does for one line: replace Xft.dpi, keep the rest.
void set_xft_dpi(Display *d, int dpi) {
    std::string text = read_resources(d);
    std::string kept;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) {
            end = text.size();
        }
        const std::string line = text.substr(pos, end - pos);
        if (line.rfind("Xft.dpi:", 0) != 0 && !line.empty()) {
            kept += line + "\n";
        }
        pos = end + 1;
    }
    kept += "Xft.dpi:\t" + std::to_string(dpi) + "\n";
    write_resources(d, kept);
}

// A minimal XSETTINGS manager (the protocol gsd-xsettings, xfsettingsd and
// xsettingsd speak) that only publishes Xft/DPI.
class XSettingsManager {
  public:
    explicit XSettingsManager(Display *d) : d_(d) {
        const std::string sel = "_XSETTINGS_S" + std::to_string(DefaultScreen(d));
        selection_ = XInternAtom(d, sel.c_str(), False);
        settings_ = XInternAtom(d, "_XSETTINGS_SETTINGS", False);
    }
    ~XSettingsManager() { stop(); }

    void start(int dpi) {
        win_ = XCreateSimpleWindow(d_, DefaultRootWindow(d_), -10, -10, 1, 1, 0, 0, 0);
        publish(dpi);
        XSetSelectionOwner(d_, selection_, win_, CurrentTime);
        XClientMessageEvent ev{};
        ev.type = ClientMessage;
        ev.window = DefaultRootWindow(d_);
        ev.message_type = XInternAtom(d_, "MANAGER", False);
        ev.format = 32;
        ev.data.l[0] = CurrentTime;
        ev.data.l[1] = static_cast<long>(selection_);
        ev.data.l[2] = static_cast<long>(win_);
        XSendEvent(d_, DefaultRootWindow(d_), False, StructureNotifyMask, reinterpret_cast<XEvent *>(&ev));
        XSync(d_, False);
    }

    void publish(int dpi) {
        std::vector<unsigned char> b;
        auto u8 = [&](unsigned v) { b.push_back(static_cast<unsigned char>(v)); };
        auto u16 = [&](unsigned v) { u8(v & 0xFFU); u8((v >> 8U) & 0xFFU); };
        auto u32 = [&](uint32_t v) { u16(v & 0xFFFFU); u16((v >> 16U) & 0xFFFFU); };
        u8(0); // LSBFirst
        u8(0);
        u8(0);
        u8(0);
        u32(++serial_);
        u32(1); // one setting
        u8(0);  // integer
        u8(0);
        u16(7);
        for (char c : std::string("Xft/DPI")) {
            u8(static_cast<unsigned char>(c));
        }
        u8(0); // pad the name to 4 bytes
        u32(serial_);
        u32(static_cast<uint32_t>(dpi * 1024));
        XChangeProperty(d_, win_, settings_, settings_, 8, PropModeReplace, b.data(), static_cast<int>(b.size()));
        XSync(d_, False);
    }

    void stop() {
        if (win_ != 0) {
            XDestroyWindow(d_, win_);
            win_ = 0;
            XSync(d_, False);
        }
    }

  private:
    Display *d_;
    Atom selection_ = 0;
    Atom settings_ = 0;
    Window win_ = 0;
    uint32_t serial_ = 0;
};

int scale_change_test() {
    Display *ctl = XOpenDisplay(nullptr);
    const std::string original = read_resources(ctl);
    set_xft_dpi(ctl, 96);
    Report report;
    App app;
    if (!app.open()) {
        std::puts("FAIL  could not open window and canvas");
        write_resources(ctl, original);
        return 1;
    }
    vx_surface_desc surface{};
    vx_window_get_surface(app.window, &surface);
    Display *dpy = static_cast<Display *>(surface.native_display);
    const Window win = static_cast<Window>(reinterpret_cast<uintptr_t>(surface.native_window));
    Display *drv_dpy = XOpenDisplay(DisplayString(dpy));
    X11Driver drv(drv_dpy, win);
    const bool wm = XGetSelectionOwner(drv_dpy, XInternAtom(drv_dpy, "WM_S0", False)) != 0;
    report.note(wm ? "window manager running (EWMH moves/resizes)" : "no window manager (backend's own move/resize)");
    drv.place(40, 40);
    app.pump(600);
    report.check(std::fabs(app.scale() - 1.0f) < 0.01f, fmt("starts at scale 1.00 with Xft.dpi 96 (got %.2f)",
                                                             static_cast<double>(app.scale())));

    auto verify = [&](float expect, const char *when, int32_t lw, int32_t lh) {
        app.pump(500);
        const float sc = app.scale();
        auto px = [sc](float logical) { return static_cast<int>(std::lround(logical * sc)); };
        const std::string w = std::string(" (") + when + ")";
        report.check(std::fabs(sc - expect) < 0.01f,
                     fmt("scale %.2f", static_cast<double>(expect)) + fmt(" (got %.2f)", static_cast<double>(sc)) + w);
        int32_t nw = 0;
        int32_t nh = 0;
        vx_window_get_size(app.window, &nw, &nh);
        report.check(nw == lw && nh == lh, fmt("logical size kept at %.0fx%.0f", lw, lh) +
                                               fmt(" (got %.0fx%.0f)", nw, nh) + w);
        drv.place(40, 40);
        app.pump(300);
        Geometry g = drv.geometry();
        int32_t pw = 0;
        int32_t ph = 0;
        vx_window_get_pixel_size(app.window, &pw, &ph);
        report.check(near(g.width, px(static_cast<float>(lw)), 2) && near(g.height, px(static_cast<float>(lh)), 2) &&
                         pw == g.width && ph == g.height,
                     fmt("X window is %.0fx%.0f px", px(static_cast<float>(lw)), px(static_cast<float>(lh))) +
                         fmt(" (got %.0fx%.0f)", g.width, g.height) + w);
        const Rgb side = drv.pixel(g.x + px(kSidebarWidth / 2.0f), g.y + g.height / 2);
        const Rgb content = drv.pixel(g.x + g.width - px(40.0f), g.y + g.height - px(40.0f));
        report.check(near_color(side, kSidebar) && near_color(content, kContent),
                     "sidebar and content pixels where they are drawn" + w);

        // Input lands where the chrome is drawn at this scale.
        const int sx = g.x + px(400.0f);
        const int sy = g.y + px(kTitleBarHeight / 2.0f);
        drv.move(sx, sy);
        app.pump(50);
        drv.button(true);
        app.pump(80);
        for (int i = 1; i <= 10; ++i) {
            drv.move(sx + 6 * i, sy + 3 * i);
            app.pump(25);
        }
        drv.button(false);
        app.pump(300);
        const Geometry moved = drv.geometry();
        report.check(near(moved.x - g.x, 60, 6) && near(moved.y - g.y, 30, 6) && moved.width == g.width,
                     fmt("title bar drag moves the window by (60,30) (got %.0f,%.0f)", moved.x - g.x,
                         moved.y - g.y) + w);
        const vx_rect green = App::light_rect(2);
        drv.move(moved.x + px(green.x + green.width / 2.0f), moved.y + px(green.y + green.height / 2.0f));
        app.pump(60);
        drv.button(true);
        app.pump(40);
        drv.button(false);
        app.pump(400);
        report.check(vx_window_is_maximized(app.window), "green light (hit test at this scale) maximizes" + w);
        vx_window_restore(app.window);
        app.pump(400);
        drv.place(40, 40);
        app.pump(300);
        g = drv.geometry();
        const int ex = g.x + g.width - 1 - std::max(1, px(kResizeBorder) / 2);
        const int ey = g.y + g.height / 2;
        drv.move(ex, ey);
        app.pump(50);
        drv.button(true);
        app.pump(80);
        for (int i = 1; i <= 5; ++i) {
            drv.move(ex + 8 * i, ey);
            app.pump(30);
        }
        drv.button(false);
        app.pump(350);
        const Geometry wider = drv.geometry();
        report.check(near(wider.width - g.width, 40, 6) && near(wider.height, g.height, 2),
                     fmt("right edge (hit test at this scale) resizes by 40 px (got %.0f)", wider.width - g.width) + w);
        report.check(!app.failed, "no rendering errors" + w);
    };
    auto logical = [&](int32_t &lw, int32_t &lh) { vx_window_get_size(app.window, &lw, &lh); };

    int32_t lw = 0;
    int32_t lh = 0;
    logical(lw, lh);
    set_xft_dpi(ctl, 144);
    verify(1.5f, "RESOURCE_MANAGER Xft.dpi 144, as KDE or xrdb set it", lw, lh);

    XSettingsManager xsettings(ctl);
    logical(lw, lh);
    xsettings.start(120);
    verify(1.25f, "XSETTINGS manager starts with Xft/DPI 120, as GNOME/Xfce/MATE do", lw, lh);

    logical(lw, lh);
    xsettings.publish(192);
    verify(2.0f, "XSETTINGS Xft/DPI changes to 192", lw, lh);

    logical(lw, lh);
    xsettings.stop();
    verify(1.5f, "XSETTINGS manager exits: back to RESOURCE_MANAGER", lw, lh);

    logical(lw, lh);
    set_xft_dpi(ctl, 96);
    verify(1.0f, "Xft.dpi back to 96", lw, lh);

    XCloseDisplay(drv_dpy);
    app.close();
    write_resources(ctl, original);
    XCloseDisplay(ctl);
    return report.finish();
}

} // namespace

int main(int argc, char **argv) {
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
    if (argc > 1 && std::strcmp(argv[1], "--scale-change") == 0) {
        return scale_change_test();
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
