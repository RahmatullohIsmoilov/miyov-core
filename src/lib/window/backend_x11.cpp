// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-window X11 backend (Xlib).
//
// Borderless: _MOTIF_WM_HINTS with decorations = 0. Custom chrome works by
// hit testing button presses: caption and edge presses are handed to the
// window manager with _NET_WM_MOVERESIZE, so moving, edge snapping/tiling and
// resizing are done by the WM exactly as for decorated windows. Without an
// EWMH window manager (e.g. a bare Xvfb) moves, resizes and maximize fall
// back to XMoveResizeWindow.
//
// Scale: Xft/DPI from the XSETTINGS manager when one runs (gsd-xsettings,
// xfsettingsd, LXQt/MATE/Cinnamon daemons, xsettingsd), otherwise Xft.dpi
// from the RESOURCE_MANAGER property (KDE, xrdb, bare window managers), each
// divided by 96 and re-read live when it changes, including a settings
// manager starting or exiting. VEXEL_SCALE=<float> overrides. Nothing here is
// specific to one desktop. X11 has one scale for all monitors.
//
// Window manager: _NET_SUPPORTING_WM_CHECK is re-read when it changes, so a
// window manager started (or replaced) after the app is picked up.
//
// Idle wakeups: the root window's properties change whenever the desktop
// does anything (focus, stacking, panels), and each change would wake the
// loop. They are only watched while the scale comes from RESOURCE_MANAGER;
// with an XSETTINGS manager that publishes Xft/DPI (GNOME, Xfce, MATE,
// Cinnamon, KDE's xsettingsd) the root is not watched for properties, and the
// window manager check is re-read when it is needed (a maximize, move or
// resize) instead. VEXEL_TRACE_EVENTS=1 prints every X event to stderr, to
// find what wakes an idle window.
//
// Idle: wait() blocks in poll() on the X connection and an eventfd that
// vx_wake_event_loop() / cross-thread invalidation write to.

#include "window_impl.hpp"

#if defined(VEXEL_HAVE_X11)

#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>

#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <bitset>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <clocale>
#include <cstring>
#include <iterator>
#include <string>

namespace vexel::window {
namespace {

constexpr long kMoveResizeTopLeft = 0;
constexpr long kMoveResizeTop = 1;
constexpr long kMoveResizeTopRight = 2;
constexpr long kMoveResizeRight = 3;
constexpr long kMoveResizeBottomRight = 4;
constexpr long kMoveResizeBottom = 5;
constexpr long kMoveResizeBottomLeft = 6;
constexpr long kMoveResizeLeft = 7;
constexpr long kMoveResizeMove = 8;
constexpr int kDoubleClickMs = 400;
constexpr int kMinLogicalWidth = 160;
constexpr int kMinLogicalHeight = 100;

int ignore_x_errors(Display *, XErrorEvent *) { return 0; }

// Xlib takes every IM callback as XIMProc; route through void(*)() so the
// cast does not trip -Wcast-function-type.
template <typename Fn> XIMProc to_xim_proc(Fn fn) {
    return reinterpret_cast<XIMProc>(reinterpret_cast<void (*)()>(fn));
}

void append_utf8(std::string &out, char32_t cp) {
    if (cp < 0x80U) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800U) {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp < 0x10000U) {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

std::u32string decode_utf8(const char *text, size_t length) {
    std::u32string out;
    for (size_t i = 0; i < length;) {
        const auto c = static_cast<unsigned char>(text[i]);
        size_t n = c < 0x80U ? 1U : (c & 0xE0U) == 0xC0U ? 2U : (c & 0xF0U) == 0xE0U ? 3U
                                    : (c & 0xF8U) == 0xF0U ? 4U : 0U;
        if (n == 0 || i + n > length) {
            out.push_back(U'\uFFFD');
            ++i;
            continue;
        }
        char32_t cp = n == 1 ? c : n == 2 ? (c & 0x1FU) : n == 3 ? (c & 0x0FU) : (c & 0x07U);
        for (size_t k = 1; k < n; ++k) {
            cp = (cp << 6U) | (static_cast<unsigned char>(text[i + k]) & 0x3FU);
        }
        out.push_back(cp);
        i += n;
    }
    return out;
}

uint32_t x_modifiers(unsigned int state) {
    uint32_t m = 0;
    if ((state & ShiftMask) != 0U) {
        m |= VX_MOD_SHIFT;
    }
    if ((state & ControlMask) != 0U) {
        m |= VX_MOD_CTRL;
    }
    if ((state & Mod1Mask) != 0U) {
        m |= VX_MOD_ALT;
    }
    if ((state & Mod4Mask) != 0U) {
        m |= VX_MOD_SUPER;
    }
    return m;
}

bool is_edge(uint32_t region) { return region >= VX_HIT_LEFT && region <= VX_HIT_BOTTOM_RIGHT; }

long moveresize_direction(uint32_t region) {
    switch (region) {
    case VX_HIT_TOP_LEFT: return kMoveResizeTopLeft;
    case VX_HIT_TOP: return kMoveResizeTop;
    case VX_HIT_TOP_RIGHT: return kMoveResizeTopRight;
    case VX_HIT_RIGHT: return kMoveResizeRight;
    case VX_HIT_BOTTOM_RIGHT: return kMoveResizeBottomRight;
    case VX_HIT_BOTTOM: return kMoveResizeBottom;
    case VX_HIT_BOTTOM_LEFT: return kMoveResizeBottomLeft;
    case VX_HIT_LEFT: return kMoveResizeLeft;
    default: return kMoveResizeMove;
    }
}

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

class X11Platform;

class X11Window final : public NativeWindow {
  public:
    X11Window(vx_window *w, X11Platform &p) : window_(w), platform_(p) {}
    ~X11Window() override;

    vx_result create(const vx_window_desc &desc);
    void handle(XEvent &ev);
    void rescale(float scale);

    void set_title(const std::string &title) override;
    void apply_chrome() override;
    void show() override;
    void minimize() override;
    void maximize() override;
    void restore() override;
    void describe_surface(vx_surface_desc &surface) const override;
    void set_text_input(bool enabled, const vx_rect &caret) override;

    Window xid() const { return xid_; }
    // Input method (re)connected or gone (XIM server started or died).
    void create_ic(XIM im);
    void drop_ic() {
        ic_ = nullptr;
        if (!preedit_.empty()) {
            preedit_.clear();
            post_composition(window_, std::string(), -1);
        }
    }
    void destroy_ic();

  private:
    void update_ic_focus();
    void lookup_text(XKeyEvent &key);
    // On-the-spot preedit callbacks (XIMPreeditCallbacks).
    static int preedit_start(XIC, XPointer client, XPointer);
    static void preedit_done(XIC, XPointer client, XPointer);
    static void preedit_draw(XIC, XPointer client, XPointer call);
    static void preedit_caret(XIC, XPointer client, XPointer call);
    void post_preedit();

    void set_wm_state(bool add);
    void read_wm_state();
    // Screen position (vx_window_get_screen_bounds), from events only.
    void query_origin();
    void read_frame_extents();
    void publish_screen_bounds();
    void update_cursor(uint32_t region);
    void begin_wm_drag(uint32_t region, const XButtonEvent &e);
    void apply_size_hints();
    vx_point logical(int x, int y) const {
        const float s = window_->dpi_scale;
        return vx_point{static_cast<float>(x) / s, static_cast<float>(y) / s};
    }

    vx_window *window_;
    X11Platform &platform_;
    Window xid_ = 0;
    Colormap colormap_ = 0;
    long event_mask_ = 0;
    // Client-area origin on the root window, and the window manager's frame
    // around it (_NET_FRAME_EXTENTS: left, right, top, bottom).
    bool reparented_ = false;
    int origin_x_ = 0;
    int origin_y_ = 0;
    long frame_[4] = {0, 0, 0, 0};
    XIC ic_ = nullptr;
    bool ime_enabled_ = false;
    vx_rect caret_{0.0f, 0.0f, 0.0f, 0.0f};
    std::u32string preedit_;
    int32_t preedit_caret_ = 0;
    uint32_t cursor_region_ = VX_HIT_CLIENT;
    uint32_t pressed_button_region_ = VX_HIT_CLIENT;
    std::bitset<256> keys_down_;
    // Double-click detection.
    int64_t last_press_ms_ = 0;
    uint32_t last_press_button_ = 99;
    int last_press_x_ = 0;
    int last_press_y_ = 0;
    // Title-bar press waiting for the pointer to move before the window
    // manager is asked to move the window (see ButtonPress).
    bool pending_wm_move_ = false;
    XButtonEvent pending_press_{};
    // Fallback drag without a window manager.
    bool manual_drag_ = false;
    uint32_t manual_region_ = VX_HIT_CLIENT;
    int drag_root_x_ = 0;
    int drag_root_y_ = 0;
    int drag_x_ = 0;
    int drag_y_ = 0;
    int drag_w_ = 0;
    int drag_h_ = 0;
    // Fallback maximize without a window manager.
    bool manual_maximized_ = false;
    int restore_x_ = 0;
    int restore_y_ = 0;
    int restore_w_ = 0;
    int restore_h_ = 0;
};

class X11Platform final : public Platform {
  public:
    ~X11Platform() override {
        if (display_ != nullptr) {
            close_im();
        }
        for (Cursor c : cursors_) {
            if (c != 0) {
                XFreeCursor(display_, c);
            }
        }
        if (display_ != nullptr && clip_window_ != 0) {
            XDestroyWindow(display_, clip_window_);
        }
        if (display_ != nullptr) {
            XCloseDisplay(display_);
        }
        if (wake_fd_ >= 0) {
            close(wake_fd_);
        }
    }

    bool init() {
        display_ = XOpenDisplay(nullptr);
        if (display_ == nullptr) {
            return false;
        }
        XSetErrorHandler(ignore_x_errors);
        wake_fd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if (wake_fd_ < 0) {
            return false;
        }
        screen_ = DefaultScreen(display_);
        root_ = RootWindow(display_, screen_);
        auto atom = [this](const char *name) { return XInternAtom(display_, name, False); };
        wm_protocols = atom("WM_PROTOCOLS");
        wm_delete_window = atom("WM_DELETE_WINDOW");
        motif_wm_hints = atom("_MOTIF_WM_HINTS");
        net_wm_name = atom("_NET_WM_NAME");
        utf8_string = atom("UTF8_STRING");
        net_wm_state = atom("_NET_WM_STATE");
        net_wm_state_max_vert = atom("_NET_WM_STATE_MAXIMIZED_VERT");
        net_wm_state_max_horz = atom("_NET_WM_STATE_MAXIMIZED_HORZ");
        net_active_window = atom("_NET_ACTIVE_WINDOW");
        net_wm_state_hidden = atom("_NET_WM_STATE_HIDDEN");
        net_wm_moveresize = atom("_NET_WM_MOVERESIZE");
        net_supporting_wm_check = atom("_NET_SUPPORTING_WM_CHECK");
        net_frame_extents = atom("_NET_FRAME_EXTENTS");
        resource_manager = atom("RESOURCE_MANAGER");
        char selection[32];
        std::snprintf(selection, sizeof(selection), "_XSETTINGS_S%d", screen_);
        xsettings_selection = atom(selection);
        xsettings_settings = atom("_XSETTINGS_SETTINGS");
        manager = atom("MANAGER");

        Bool detectable = False;
        XkbSetDetectableAutoRepeat(display_, True, &detectable);
        // StructureNotifyMask: settings managers announce themselves with a
        // MANAGER client message to the root window.
        trace_ = get_env("VEXEL_TRACE_EVENTS") == "1";
        detect_wm();
        watch_xsettings(); // also selects the root window's events
        scale_ = read_scale();

        const unsigned int shapes[] = {XC_left_ptr,           XC_left_ptr,
                                       XC_left_side,          XC_right_side,
                                       XC_top_side,           XC_bottom_side,
                                       XC_top_left_corner,    XC_top_right_corner,
                                       XC_bottom_left_corner, XC_bottom_right_corner};
        for (size_t i = 0; i < std::size(shapes); ++i) {
            cursors_[i] = XCreateFontCursor(display_, shapes[i]);
        }
        open_im();
        return true;
    }

    // ---- input method (XIM: IBus, Fcitx, the local compose table) ----------

    XIM im() const { return im_; }

    void open_im() {
        if (im_ != nullptr) {
            return;
        }
        // XIM reads XMODIFIERS (@im=ibus, @im=fcitx) and needs a locale with a
        // multibyte charset. Apps often leave LC_CTYPE as "C"; switch to the
        // user's (or C.UTF-8) only while the input method is opened.
        const char *current = std::setlocale(LC_CTYPE, nullptr);
        const std::string saved = current != nullptr ? current : "C";
        const bool plain = saved == "C" || saved == "POSIX";
        if (plain) {
            const char *user = std::setlocale(LC_CTYPE, "");
            if (user == nullptr || std::string(user) == "C" || std::string(user) == "POSIX") {
                std::setlocale(LC_CTYPE, "C.UTF-8");
            }
        }
        if (XSupportsLocale() != False) {
            XSetLocaleModifiers("");
            im_ = XOpenIM(display_, nullptr, nullptr, nullptr);
            if (im_ == nullptr) {
                XSetLocaleModifiers("@im=none"); // local compose only
                im_ = XOpenIM(display_, nullptr, nullptr, nullptr);
            }
        }
        if (im_ != nullptr) {
            XIMCallback destroy{};
            destroy.client_data = reinterpret_cast<XPointer>(this);
            destroy.callback = reinterpret_cast<XIMProc>(&X11Platform::im_destroyed);
            XSetIMValues(im_, XNDestroyCallback, &destroy, nullptr);
        } else if (!instantiate_registered_) {
            // No server yet (IBus/Fcitx may start after the app).
            instantiate_registered_ =
                XRegisterIMInstantiateCallback(display_, nullptr, nullptr, nullptr,
                                               &X11Platform::im_instantiated,
                                               reinterpret_cast<XPointer>(this)) != False;
        }
        if (plain) {
            std::setlocale(LC_CTYPE, saved.c_str());
        }
        if (trace_) {
            std::fprintf(stderr, "[vexel x11] input method: %s\n",
                         im_ != nullptr ? XLocaleOfIM(im_) : "none");
        }
    }

    static void im_destroyed(XIM, XPointer client, XPointer) {
        auto *self = reinterpret_cast<X11Platform *>(client);
        self->im_ = nullptr; // the server is gone: its ICs are already invalid
        for (X11Window *w : self->windows_) {
            w->drop_ic();
        }
        self->instantiate_registered_ =
            XRegisterIMInstantiateCallback(self->display_, nullptr, nullptr, nullptr,
                                           &X11Platform::im_instantiated, client) != False;
    }

    static void im_instantiated(Display *, XPointer client, XPointer) {
        auto *self = reinterpret_cast<X11Platform *>(client);
        if (self->instantiate_registered_) {
            XUnregisterIMInstantiateCallback(self->display_, nullptr, nullptr, nullptr,
                                             &X11Platform::im_instantiated, client);
            self->instantiate_registered_ = false;
        }
        self->open_im();
        if (self->im_ != nullptr) {
            for (X11Window *w : self->windows_) {
                w->create_ic(self->im_);
            }
        }
    }

    void close_im() {
        for (X11Window *w : windows_) {
            w->destroy_ic();
        }
        if (instantiate_registered_) {
            XUnregisterIMInstantiateCallback(display_, nullptr, nullptr, nullptr,
                                             &X11Platform::im_instantiated,
                                             reinterpret_cast<XPointer>(this));
            instantiate_registered_ = false;
        }
        if (im_ != nullptr) {
            XCloseIM(im_);
            im_ = nullptr;
        }
    }

    const char *name() const override { return "x11"; }

    vx_result create_window(vx_window &window, const vx_window_desc &desc) override {
        auto native = std::make_unique<X11Window>(&window, *this);
        X11Window *raw = native.get();
        window.native = std::move(native);
        const vx_result r = raw->create(desc);
        if (r != VX_OK) {
            window.native.reset();
            return r;
        }
        try {
            windows_.push_back(raw);
        } catch (const std::bad_alloc &) {
            window.native.reset();
            return VX_ERROR_OUT_OF_MEMORY;
        }
        return VX_OK;
    }

    void forget(X11Window *w) { windows_.erase(std::remove(windows_.begin(), windows_.end(), w), windows_.end()); }

    void pump() override {
        while (XPending(display_) > 0) {
            XEvent ev;
            XNextEvent(display_, &ev);
            if (trace_) {
                trace(ev);
            }
            // The input method takes the keys it composes with (and its own
            // protocol messages); everything else is ours.
            if (XFilterEvent(&ev, None) != False) {
                continue;
            }
            if (ev.xany.window == root_) {
                if (ev.type == PropertyNotify && ev.xproperty.atom == resource_manager) {
                    rescale_all();
                } else if (ev.type == PropertyNotify && ev.xproperty.atom == net_supporting_wm_check) {
                    detect_wm();
                } else if (ev.type == ClientMessage && ev.xclient.message_type == manager &&
                           static_cast<Atom>(ev.xclient.data.l[1]) == xsettings_selection) {
                    watch_xsettings(); // a settings manager started
                    rescale_all();
                }
                continue;
            }
            if (clip_window_ != 0 && ev.xany.window == clip_window_) {
                handle_clipboard_event(ev);
                continue;
            }
            if (xsettings_owner_ != 0 && ev.xany.window == xsettings_owner_) {
                if (ev.type == DestroyNotify) {
                    watch_xsettings(); // the settings manager exited
                    rescale_all();
                } else if (ev.type == PropertyNotify && ev.xproperty.atom == xsettings_settings) {
                    rescale_all();
                }
                continue;
            }
            for (X11Window *w : windows_) {
                if (w->xid() == ev.xany.window) {
                    w->handle(ev);
                    break;
                }
            }
        }
        XFlush(display_);
    }

    void wait(uint32_t timeout_ms) override {
        if (XEventsQueued(display_, QueuedAfterFlush) > 0) {
            return;
        }
        pollfd fds[2] = {{ConnectionNumber(display_), POLLIN, 0}, {wake_fd_, POLLIN, 0}};
        const int timeout = timeout_ms == VX_WAIT_FOREVER
                                ? -1
                                : static_cast<int>(std::min<uint32_t>(timeout_ms, 0x7FFFFFFFU));
        int r = 0;
        do {
            r = poll(fds, 2, timeout);
        } while (r < 0 && errno == EINTR);
        if ((fds[1].revents & POLLIN) != 0) {
            uint64_t value = 0;
            ssize_t n = read(wake_fd_, &value, sizeof(value));
            (void)n;
        }
    }

    void wake() override {
        const uint64_t one = 1;
        ssize_t n = write(wake_fd_, &one, sizeof(one));
        (void)n;
    }

    // ---- clipboard: the CLIPBOARD selection, owned by a hidden window ----

    bool set_clipboard(vx_window &window, const std::string &utf8) override {
        (void)window;
        if (!ensure_clip_window()) {
            return false;
        }
        clip_text_ = utf8;
        XSetSelectionOwner(display_, clip_atoms_[kClipboard], clip_window_, CurrentTime);
        clip_owned_ = XGetSelectionOwner(display_, clip_atoms_[kClipboard]) == clip_window_;
        XFlush(display_);
        return clip_owned_;
    }

    bool get_clipboard(vx_window &window, std::string &out) override {
        (void)window;
        if (!ensure_clip_window()) {
            return false;
        }
        out.clear();
        const Window owner = XGetSelectionOwner(display_, clip_atoms_[kClipboard]);
        if (owner == None) {
            return true; // empty clipboard
        }
        if (owner == clip_window_) {
            out = clip_text_;
            return true;
        }
        // Ask the owner to convert it to UTF-8 (then plain STRING) into a
        // property of our window, and wait for its SelectionNotify.
        for (const Atom target : {utf8_string, static_cast<Atom>(XA_STRING)}) {
            XDeleteProperty(display_, clip_window_, clip_atoms_[kProperty]);
            XConvertSelection(display_, clip_atoms_[kClipboard], target, clip_atoms_[kProperty], clip_window_,
                              CurrentTime);
            XFlush(display_);
            XEvent ev{};
            if (!wait_selection_notify(ev)) {
                return true; // the owner did not answer: treat as empty
            }
            if (ev.xselection.property == None) {
                continue; // that target is not supported: try the next
            }
            read_clip_property(out);
            return true;
        }
        return true;
    }

    Display *display() const { return display_; }
    int screen() const { return screen_; }
    Window root() const { return root_; }
    float scale() const { return scale_; }
    // Re-read on use while the root's properties are not watched (it costs
    // two round trips, on a maximize, move or resize only).
    bool has_wm() {
        if (!root_props_) {
            detect_wm();
        }
        return has_wm_;
    }
    Cursor cursor(uint32_t region) const {
        return region < cursors_.size() ? cursors_[region] : cursors_[0];
    }

    Atom wm_protocols = 0;
    Atom wm_delete_window = 0;
    Atom motif_wm_hints = 0;
    Atom net_wm_name = 0;
    Atom utf8_string = 0;
    Atom net_wm_state = 0;
    Atom net_wm_state_max_vert = 0;
    Atom net_wm_state_max_horz = 0;
    Atom net_active_window = 0;
    Atom net_wm_state_hidden = 0;
    Atom net_wm_moveresize = 0;
    Atom net_supporting_wm_check = 0;
    Atom net_frame_extents = 0;
    Atom resource_manager = 0;
    Atom xsettings_selection = 0;
    Atom xsettings_settings = 0;
    Atom manager = 0;

  private:
    XIM im_ = nullptr;
    bool instantiate_registered_ = false;

    enum ClipAtom { kClipboard = 0, kTargets, kText, kProperty, kIncr, kAtomPair, kMultiple, kClipAtomCount };
    Window clip_window_ = 0;
    Atom clip_atoms_[kClipAtomCount] = {};
    std::string clip_text_;
    bool clip_owned_ = false;

    bool ensure_clip_window() {
        if (clip_window_ != 0) {
            return true;
        }
        const char *names[kClipAtomCount] = {"CLIPBOARD", "TARGETS",   "TEXT",    "VEXEL_CLIPBOARD",
                                             "INCR",      "ATOM_PAIR", "MULTIPLE"};
        if (XInternAtoms(display_, const_cast<char **>(names), kClipAtomCount, False, clip_atoms_) == 0) {
            return false;
        }
        XSetWindowAttributes attrs{};
        attrs.event_mask = PropertyChangeMask;
        clip_window_ = XCreateWindow(display_, root_, -10, -10, 1, 1, 0, 0, InputOnly, CopyFromParent,
                                     CWEventMask, &attrs);
        return clip_window_ != 0;
    }

    // Wait up to 500 ms for our SelectionNotify; other events stay queued.
    bool wait_selection_notify(XEvent &out) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        for (;;) {
            if (XCheckTypedWindowEvent(display_, clip_window_, SelectionNotify, &out) != False) {
                return true;
            }
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  deadline - std::chrono::steady_clock::now())
                                  .count();
            if (left <= 0) {
                return false;
            }
            pollfd fd{ConnectionNumber(display_), POLLIN, 0};
            if (poll(&fd, 1, static_cast<int>(left)) > 0) {
                XEventsQueued(display_, QueuedAfterReading);
            }
        }
    }

    void read_clip_property(std::string &out) {
        Atom type = 0;
        int format = 0;
        unsigned long items = 0;
        unsigned long after = 0;
        unsigned char *data = nullptr;
        // Up to 64 MB in one read; INCR transfers (very large copies) are
        // not supported and read as empty.
        if (XGetWindowProperty(display_, clip_window_, clip_atoms_[kProperty], 0, 16L * 1024L * 1024L, True,
                               AnyPropertyType, &type, &format, &items, &after, &data) == Success &&
            data != nullptr) {
            if (type != clip_atoms_[kIncr] && format == 8) {
                out.assign(reinterpret_cast<const char *>(data), items);
            }
            XFree(data);
        }
    }

    // Another client asks for our selection, or takes it over.
    void handle_clipboard_event(XEvent &ev) {
        if (ev.type == SelectionClear && ev.xselectionclear.selection == clip_atoms_[kClipboard]) {
            clip_owned_ = false;
            clip_text_.clear();
            clip_text_.shrink_to_fit();
            return;
        }
        if (ev.type != SelectionRequest) {
            return;
        }
        const XSelectionRequestEvent &req = ev.xselectionrequest;
        XSelectionEvent reply{};
        reply.type = SelectionNotify;
        reply.display = req.display;
        reply.requestor = req.requestor;
        reply.selection = req.selection;
        reply.target = req.target;
        reply.time = req.time;
        reply.property = None;
        // Obsolete clients send property None: use the target name.
        const Atom property = req.property != None ? req.property : req.target;
        if (clip_owned_ && req.selection == clip_atoms_[kClipboard]) {
            if (req.target == clip_atoms_[kTargets]) {
                const Atom targets[] = {clip_atoms_[kTargets], utf8_string, clip_atoms_[kText], XA_STRING};
                XChangeProperty(display_, req.requestor, property, XA_ATOM, 32, PropModeReplace,
                                reinterpret_cast<const unsigned char *>(targets),
                                static_cast<int>(std::size(targets)));
                reply.property = property;
            } else if (req.target == utf8_string || req.target == clip_atoms_[kText] || req.target == XA_STRING) {
                // STRING is Latin-1: send ASCII as is and other characters as '?'.
                std::string latin;
                const std::string *send = &clip_text_;
                if (req.target == XA_STRING) {
                    for (size_t i = 0; i < clip_text_.size(); ++i) {
                        const auto c = static_cast<unsigned char>(clip_text_[i]);
                        if (c < 0x80U) {
                            latin.push_back(static_cast<char>(c));
                        } else if ((c & 0xC0U) == 0xC0U) {
                            latin.push_back('?');
                        }
                    }
                    send = &latin;
                }
                XChangeProperty(display_, req.requestor, property,
                                req.target == XA_STRING ? static_cast<Atom>(XA_STRING) : utf8_string, 8,
                                PropModeReplace, reinterpret_cast<const unsigned char *>(send->data()),
                                static_cast<int>(send->size()));
                reply.property = property;
            }
        }
        XEvent out{};
        out.xselection = reply;
        XSendEvent(display_, req.requestor, False, NoEventMask, &out);
        XFlush(display_);
    }

    void rescale_all() {
        update_root_selection();
        const float s = read_scale();
        if (std::fabs(s - scale_) > 1e-4f) {
            scale_ = s;
            for (X11Window *w : windows_) {
                w->rescale(s);
            }
        }
    }

    // Follow the current XSETTINGS manager window (or none).
    void watch_xsettings() {
        XGrabServer(display_); // owner lookup and XSelectInput without a race
        xsettings_owner_ = XGetSelectionOwner(display_, xsettings_selection);
        if (xsettings_owner_ != 0) {
            XSelectInput(display_, xsettings_owner_, PropertyChangeMask | StructureNotifyMask);
        }
        XUngrabServer(display_);
        update_root_selection();
        XFlush(display_);
    }

    // Root properties (RESOURCE_MANAGER, _NET_SUPPORTING_WM_CHECK) are only
    // watched while the scale does not come from XSETTINGS; StructureNotify
    // (a settings manager's MANAGER announcement) always is.
    void update_root_selection() {
        const float settings_dpi = xsettings_owner_ != 0 ? xsettings_dpi() : 0.0f;
        const bool want = !(settings_dpi >= 48.0f && settings_dpi <= 384.0f);
        if (root_selected_ && want == root_props_) {
            return;
        }
        XSelectInput(display_, root_, StructureNotifyMask | (want ? PropertyChangeMask : 0L));
        root_selected_ = true;
        root_props_ = want;
        if (want) {
            detect_wm(); // may have changed while unwatched
        }
    }

    void trace(const XEvent &ev) {
        static const char *const names[] = {
            "", "", "KeyPress", "KeyRelease", "ButtonPress", "ButtonRelease", "MotionNotify", "EnterNotify",
            "LeaveNotify", "FocusIn", "FocusOut", "KeymapNotify", "Expose", "GraphicsExpose", "NoExpose",
            "VisibilityNotify", "CreateNotify", "DestroyNotify", "UnmapNotify", "MapNotify", "MapRequest",
            "ReparentNotify", "ConfigureNotify", "ConfigureRequest", "GravityNotify", "ResizeRequest",
            "CirculateNotify", "CirculateRequest", "PropertyNotify", "SelectionClear", "SelectionRequest",
            "SelectionNotify", "ColormapNotify", "ClientMessage", "MappingNotify", "GenericEvent"};
        const char *type = ev.type >= 0 && ev.type < static_cast<int>(std::size(names)) ? names[ev.type] : "?";
        const char *where = ev.xany.window == root_ ? "root" : (ev.xany.window == xsettings_owner_ ? "xsettings" : "window");
        char *atom = nullptr;
        if (ev.type == PropertyNotify) {
            atom = XGetAtomName(display_, ev.xproperty.atom);
        } else if (ev.type == ClientMessage) {
            atom = XGetAtomName(display_, ev.xclient.message_type);
        }
        std::fprintf(stderr, "vexel x11 event: %s on %s 0x%lx%s%s\n", type, where,
                     static_cast<unsigned long>(ev.xany.window), atom != nullptr ? " " : "",
                     atom != nullptr ? atom : "");
        if (atom != nullptr) {
            XFree(atom);
        }
    }

    // Xft/DPI (in 1/1024 dpi) from the XSETTINGS manager; 0 when absent.
    float xsettings_dpi() const {
        if (xsettings_owner_ == 0) {
            return 0.0f;
        }
        Atom type = 0;
        int format = 0;
        unsigned long count = 0;
        unsigned long after = 0;
        unsigned char *data = nullptr;
        if (XGetWindowProperty(display_, xsettings_owner_, xsettings_settings, 0, 1 << 16, False, AnyPropertyType,
                               &type, &format, &count, &after, &data) != Success ||
            data == nullptr) {
            return 0.0f;
        }
        const float dpi = parse_xsettings_dpi(data, count);
        XFree(data);
        return dpi;
    }

    static float parse_xsettings_dpi(const unsigned char *p, unsigned long size) {
        if (size < 12) {
            return 0.0f;
        }
        const bool msb = p[0] == 1; // MSBFirst
        auto u16 = [msb](const unsigned char *b) {
            return msb ? static_cast<uint32_t>((b[0] << 8) | b[1]) : static_cast<uint32_t>((b[1] << 8) | b[0]);
        };
        auto u32 = [msb](const unsigned char *b) {
            return msb ? (static_cast<uint32_t>(b[0]) << 24) | (static_cast<uint32_t>(b[1]) << 16) |
                             (static_cast<uint32_t>(b[2]) << 8) | b[3]
                       : (static_cast<uint32_t>(b[3]) << 24) | (static_cast<uint32_t>(b[2]) << 16) |
                             (static_cast<uint32_t>(b[1]) << 8) | b[0];
        };
        auto pad4 = [](unsigned long n) { return (n + 3UL) & ~3UL; };
        const uint32_t n_settings = u32(p + 8);
        unsigned long off = 12;
        for (uint32_t i = 0; i < n_settings; ++i) {
            if (off + 4 > size) {
                return 0.0f;
            }
            const unsigned char kind = p[off];
            const uint32_t name_len = u16(p + off + 2);
            const unsigned long name_at = off + 4;
            off = name_at + pad4(name_len) + 4; // name, last-change serial
            if (off > size) {
                return 0.0f;
            }
            const bool is_dpi = name_len == 7 && std::memcmp(p + name_at, "Xft/DPI", 7) == 0;
            if (kind == 0) { // integer
                if (off + 4 > size) {
                    return 0.0f;
                }
                const auto value = static_cast<int32_t>(u32(p + off));
                off += 4;
                if (is_dpi) {
                    return value > 0 ? static_cast<float>(value) / 1024.0f : 0.0f;
                }
            } else if (kind == 1) { // string
                if (off + 4 > size) {
                    return 0.0f;
                }
                off += 4 + pad4(u32(p + off));
            } else if (kind == 2) { // color
                off += 8;
            } else {
                return 0.0f;
            }
        }
        return 0.0f;
    }

    // EWMH: the root names a check window that names itself. A stale root
    // property (window manager gone) fails the second read.
    void detect_wm() {
        auto check_of = [this](Window w) -> Window {
            Atom type = 0;
            int format = 0;
            unsigned long count = 0;
            unsigned long after = 0;
            unsigned char *data = nullptr;
            Window out = 0;
            if (XGetWindowProperty(display_, w, net_supporting_wm_check, 0, 1, False, XA_WINDOW, &type, &format,
                                   &count, &after, &data) == Success &&
                data != nullptr && count == 1 && format == 32) {
                out = static_cast<Window>(reinterpret_cast<const unsigned long *>(data)[0]);
            }
            if (data != nullptr) {
                XFree(data);
            }
            return out;
        };
        const Window check = check_of(root_);
        has_wm_ = check != 0 && check_of(check) == check;
    }

    float read_scale() const {
        const std::string forced = get_env("VEXEL_SCALE");
        if (!forced.empty()) {
            const float s = std::strtof(forced.c_str(), nullptr);
            if (s >= 0.5f && s <= 4.0f) {
                return s;
            }
        }
        const float settings_dpi = xsettings_dpi();
        if (settings_dpi >= 48.0f && settings_dpi <= 384.0f) {
            return settings_dpi / 96.0f;
        }
        float scale = 1.0f;
        // XResourceManagerString caches the value from connection time; read
        // the live property instead so changes are picked up.
        Atom type = 0;
        int format = 0;
        unsigned long count = 0;
        unsigned long after = 0;
        unsigned char *data = nullptr;
        if (XGetWindowProperty(display_, root_, resource_manager, 0, 1 << 20, False, XA_STRING,
                               &type, &format, &count, &after, &data) == Success &&
            data != nullptr) {
            const char *text = reinterpret_cast<const char *>(data);
            const char *key = std::strstr(text, "Xft.dpi:");
            if (key != nullptr) {
                const float dpi = std::strtof(key + 8, nullptr);
                if (dpi >= 48.0f && dpi <= 384.0f) {
                    scale = dpi / 96.0f;
                }
            }
            XFree(data);
        }
        return scale;
    }

    Display *display_ = nullptr;
    int screen_ = 0;
    Window root_ = 0;
    int wake_fd_ = -1;
    float scale_ = 1.0f;
    bool has_wm_ = false;
    bool root_selected_ = false;
    bool root_props_ = false;
    bool trace_ = false;
    Window xsettings_owner_ = 0;
    std::array<Cursor, 10> cursors_{};
    std::vector<X11Window *> windows_;
};

X11Window::~X11Window() {
    platform_.forget(this);
    destroy_ic();
    Display *d = platform_.display();
    if (xid_ != 0) {
        XDestroyWindow(d, xid_);
    }
    if (colormap_ != 0) {
        XFreeColormap(d, colormap_);
    }
    XFlush(d);
}

// ---- input method -----------------------------------------------------------

void X11Window::create_ic(XIM im) {
    if (im == nullptr || ic_ != nullptr || xid_ == 0) {
        return;
    }
    XIMStyles *styles = nullptr;
    if (XGetIMValues(im, XNQueryInputStyle, &styles, nullptr) != nullptr || styles == nullptr) {
        return;
    }
    // Prefer on-the-spot (we draw the preedit inline), then root-window
    // style (the IM shows the preedit in its own popup).
    XIMStyle chosen = 0;
    const XIMStyle wanted[] = {XIMPreeditCallbacks | XIMStatusNothing,
                               XIMPreeditNothing | XIMStatusNothing,
                               XIMPreeditNone | XIMStatusNone};
    for (XIMStyle want : wanted) {
        for (unsigned short i = 0; i < styles->count_styles && chosen == 0; ++i) {
            if (styles->supported_styles[i] == want) {
                chosen = want;
            }
        }
    }
    XFree(styles);
    if (chosen == 0) {
        return;
    }
    if ((chosen & XIMPreeditCallbacks) != 0) {
        XIMCallback start{reinterpret_cast<XPointer>(this), to_xim_proc(&X11Window::preedit_start)};
        XIMCallback done{reinterpret_cast<XPointer>(this), to_xim_proc(&X11Window::preedit_done)};
        XIMCallback draw{reinterpret_cast<XPointer>(this), to_xim_proc(&X11Window::preedit_draw)};
        XIMCallback caret{reinterpret_cast<XPointer>(this), to_xim_proc(&X11Window::preedit_caret)};
        XVaNestedList preedit = XVaCreateNestedList(0, XNPreeditStartCallback, &start, XNPreeditDoneCallback,
                                                    &done, XNPreeditDrawCallback, &draw,
                                                    XNPreeditCaretCallback, &caret, nullptr);
        ic_ = XCreateIC(im, XNInputStyle, chosen, XNClientWindow, xid_, XNFocusWindow, xid_,
                        XNPreeditAttributes, preedit, nullptr);
        XFree(preedit);
    } else {
        ic_ = XCreateIC(im, XNInputStyle, chosen, XNClientWindow, xid_, XNFocusWindow, xid_, nullptr);
    }
    if (ic_ == nullptr) {
        return;
    }
    long filter = 0;
    if (XGetICValues(ic_, XNFilterEvents, &filter, nullptr) == nullptr) {
        XSelectInput(platform_.display(), xid_, event_mask_ | filter);
    }
    update_ic_focus();
}

void X11Window::destroy_ic() {
    if (ic_ != nullptr) {
        XDestroyIC(ic_);
        ic_ = nullptr;
    }
    preedit_.clear();
}

void X11Window::update_ic_focus() {
    if (ic_ == nullptr) {
        return;
    }
    if (window_->focused && ime_enabled_) {
        XSetICFocus(ic_);
    } else {
        XUnsetICFocus(ic_);
    }
}

void X11Window::set_text_input(bool enabled, const vx_rect &caret) {
    caret_ = caret;
    if (enabled != ime_enabled_) {
        ime_enabled_ = enabled;
        if (!enabled && ic_ != nullptr && !preedit_.empty()) {
            char *rest = XmbResetIC(ic_); // drop the unfinished composition
            if (rest != nullptr) {
                XFree(rest);
            }
            preedit_.clear();
        }
        update_ic_focus();
    }
    if (ic_ != nullptr && enabled) {
        const float s = window_->dpi_scale;
        XPoint spot{static_cast<short>(std::clamp(std::lround(caret.x * s), -32768L, 32767L)),
                    static_cast<short>(std::clamp(std::lround((caret.y + caret.height) * s), -32768L, 32767L))};
        XVaNestedList attrs = XVaCreateNestedList(0, XNSpotLocation, &spot, nullptr);
        XSetICValues(ic_, XNPreeditAttributes, attrs, nullptr); // ignored by styles without a spot
        XFree(attrs);
    }
    XFlush(platform_.display());
}

void X11Window::lookup_text(XKeyEvent &key) {
    char stack[64];
    std::string heap;
    char *buffer = stack;
    int size = static_cast<int>(sizeof(stack));
    KeySym keysym = 0;
    int length = 0;
    if (ic_ != nullptr) {
        Status status = 0;
        length = Xutf8LookupString(ic_, &key, buffer, size, &keysym, &status);
        if (status == XBufferOverflow) {
            heap.resize(static_cast<size_t>(length) + 1U);
            buffer = heap.data();
            size = length + 1;
            length = Xutf8LookupString(ic_, &key, buffer, size, &keysym, &status);
        }
        if (status != XLookupChars && status != XLookupBoth) {
            return;
        }
    } else {
        // No input method at all: Latin-1 from the core keymap.
        length = XLookupString(&key, buffer, size, &keysym, nullptr);
        std::string utf8;
        for (int i = 0; i < length; ++i) {
            append_utf8(utf8, static_cast<unsigned char>(buffer[i]));
        }
        post_text(window_, utf8.data(), utf8.size());
        return;
    }
    if (length > 0) {
        // A commit ends the composition; IBus does not always send an
        // empty preedit draw first.
        if (!preedit_.empty()) {
            preedit_.clear();
            preedit_caret_ = 0;
            post_composition(window_, std::string(), -1);
        }
        post_text(window_, buffer, static_cast<size_t>(length));
    }
}

int X11Window::preedit_start(XIC, XPointer client, XPointer) {
    auto *self = reinterpret_cast<X11Window *>(client);
    self->preedit_.clear();
    self->preedit_caret_ = 0;
    return -1; // no length limit
}

void X11Window::preedit_done(XIC, XPointer client, XPointer) {
    auto *self = reinterpret_cast<X11Window *>(client);
    self->preedit_.clear();
    self->preedit_caret_ = 0;
    post_composition(self->window_, std::string(), -1);
}

void X11Window::preedit_draw(XIC, XPointer client, XPointer call) {
    auto *self = reinterpret_cast<X11Window *>(client);
    const auto *draw = reinterpret_cast<const XIMPreeditDrawCallbackStruct *>(call);
    if (draw == nullptr) {
        return;
    }
    std::u32string &text = self->preedit_;
    const size_t first = std::min(static_cast<size_t>(std::max(draw->chg_first, 0)), text.size());
    const size_t count = std::min(static_cast<size_t>(std::max(draw->chg_length, 0)), text.size() - first);
    std::u32string inserted;
    if (draw->text != nullptr) {
        if (draw->text->encoding_is_wchar != False) {
            const wchar_t *w = draw->text->string.wide_char;
            for (unsigned short i = 0; w != nullptr && i < draw->text->length; ++i) {
                inserted.push_back(static_cast<char32_t>(w[i]));
            }
        } else if (draw->text->string.multi_byte != nullptr) {
            // The IM was opened in a UTF-8 locale, so multi_byte is UTF-8.
            const char *mb = draw->text->string.multi_byte;
            inserted = decode_utf8(mb, std::strlen(mb));
        }
    }
    try {
        text.replace(first, count, inserted);
    } catch (const std::bad_alloc &) {
        return;
    }
    self->preedit_caret_ = std::clamp(draw->caret, 0, static_cast<int>(text.size()));
    self->post_preedit();
}

void X11Window::preedit_caret(XIC, XPointer client, XPointer call) {
    auto *self = reinterpret_cast<X11Window *>(client);
    auto *caret = reinterpret_cast<XIMPreeditCaretCallbackStruct *>(call);
    if (caret == nullptr) {
        return;
    }
    const int size = static_cast<int>(self->preedit_.size());
    switch (caret->direction) {
    case XIMAbsolutePosition:
        self->preedit_caret_ = std::clamp(caret->position, 0, size);
        break;
    case XIMForwardChar:
        self->preedit_caret_ = std::min(self->preedit_caret_ + 1, size);
        break;
    case XIMBackwardChar:
        self->preedit_caret_ = std::max(self->preedit_caret_ - 1, 0);
        break;
    case XIMLineStart:
        self->preedit_caret_ = 0;
        break;
    case XIMLineEnd:
        self->preedit_caret_ = size;
        break;
    default:
        break;
    }
    caret->position = self->preedit_caret_;
    self->post_preedit();
}

void X11Window::post_preedit() {
    if (!ime_enabled_) {
        return;
    }
    std::string utf8;
    int32_t cursor = -1;
    for (size_t i = 0; i < preedit_.size(); ++i) {
        if (static_cast<int32_t>(i) == preedit_caret_) {
            cursor = static_cast<int32_t>(utf8.size());
        }
        append_utf8(utf8, preedit_[i]);
    }
    if (preedit_caret_ >= static_cast<int32_t>(preedit_.size())) {
        cursor = static_cast<int32_t>(utf8.size());
    }
    post_composition(window_, utf8, preedit_.empty() ? -1 : cursor);
}

vx_result X11Window::create(const vx_window_desc &desc) {
    Display *d = platform_.display();
    const float scale = platform_.scale();
    window_->dpi_scale = scale;
    window_->pixel_width = to_physical(desc.width, scale);
    window_->pixel_height = to_physical(desc.height, scale);

    XSetWindowAttributes attrs{};
    unsigned long mask = CWEventMask | CWBackPixmap | CWBorderPixel;
    attrs.background_pixmap = None; // no server-side clear: no flicker
    attrs.border_pixel = 0;
    attrs.event_mask = ExposureMask | StructureNotifyMask | KeyPressMask | KeyReleaseMask |
                       ButtonPressMask | ButtonReleaseMask | PointerMotionMask | EnterWindowMask |
                       LeaveWindowMask | FocusChangeMask | PropertyChangeMask;
    event_mask_ = attrs.event_mask;
    Visual *visual = DefaultVisual(d, platform_.screen());
    int depth = DefaultDepth(d, platform_.screen());
    if ((window_->flags & (VX_WINDOW_TRANSPARENT | VX_WINDOW_ROUNDED)) != 0U) {
        XVisualInfo info{};
        if (XMatchVisualInfo(d, platform_.screen(), 32, TrueColor, &info) != 0) {
            visual = info.visual;
            depth = 32;
            colormap_ = XCreateColormap(d, platform_.root(), visual, AllocNone);
            attrs.colormap = colormap_;
            mask |= CWColormap;
        }
    }
    xid_ = XCreateWindow(d, platform_.root(), 0, 0, static_cast<unsigned>(window_->pixel_width),
                         static_cast<unsigned>(window_->pixel_height), 0, depth, InputOutput,
                         visual, mask, &attrs);
    if (xid_ == 0) {
        return VX_ERROR_PLATFORM;
    }
    Atom protocols[] = {platform_.wm_delete_window};
    XSetWMProtocols(d, xid_, protocols, 1);
    XClassHint class_hint{};
    char res_name[] = "vexel";
    char res_class[] = "VexelUI";
    class_hint.res_name = res_name;
    class_hint.res_class = res_class;
    XSetClassHint(d, xid_, &class_hint);
    set_title(window_->title);
    apply_size_hints();
    apply_chrome();
    create_ic(platform_.im());
    publish_screen_bounds(); // created at (0, 0) on the root window
    if ((window_->flags & VX_WINDOW_HIDDEN) == 0U) {
        XMapWindow(d, xid_);
    }
    XFlush(d);
    return VX_OK;
}

void X11Window::apply_size_hints() {
    XSizeHints *hints = XAllocSizeHints();
    if (hints == nullptr) {
        return;
    }
    const float s = window_->dpi_scale;
    hints->flags = PMinSize;
    hints->min_width = to_physical(kMinLogicalWidth, s);
    hints->min_height = to_physical(kMinLogicalHeight, s);
    if ((window_->flags & VX_WINDOW_RESIZABLE) == 0U) {
        hints->flags |= PMaxSize;
        hints->min_width = hints->max_width = window_->pixel_width;
        hints->min_height = hints->max_height = window_->pixel_height;
    }
    XSetWMNormalHints(platform_.display(), xid_, hints);
    XFree(hints);
}

void X11Window::set_title(const std::string &title) {
    Display *d = platform_.display();
    XStoreName(d, xid_, title.c_str());
    XChangeProperty(d, xid_, platform_.net_wm_name, platform_.utf8_string, 8, PropModeReplace,
                    reinterpret_cast<const unsigned char *>(title.c_str()),
                    static_cast<int>(title.size()));
}

void X11Window::apply_chrome() {
    struct MotifHints {
        unsigned long flags;
        unsigned long functions;
        unsigned long decorations;
        long input_mode;
        unsigned long status;
    } hints{};
    const bool borderless = (window_->flags & VX_WINDOW_BORDERLESS) != 0U;
    hints.flags = 2; // MWM_HINTS_DECORATIONS
    hints.decorations = borderless ? 0 : 1;
    XChangeProperty(platform_.display(), xid_, platform_.motif_wm_hints, platform_.motif_wm_hints,
                    32, PropModeReplace, reinterpret_cast<unsigned char *>(&hints), 5);
}

void X11Window::show() {
    XMapWindow(platform_.display(), xid_);
    XFlush(platform_.display());
}

void X11Window::minimize() {
    XIconifyWindow(platform_.display(), xid_, platform_.screen());
    XFlush(platform_.display());
}

void X11Window::set_wm_state(bool add) {
    Display *d = platform_.display();
    if (!platform_.has_wm()) {
        // No window manager: emulate maximize by covering the screen.
        if (add && !manual_maximized_) {
            Window child = 0;
            XTranslateCoordinates(d, xid_, platform_.root(), 0, 0, &restore_x_, &restore_y_, &child);
            restore_w_ = window_->pixel_width;
            restore_h_ = window_->pixel_height;
            manual_maximized_ = true;
            XMoveResizeWindow(d, xid_, 0, 0,
                              static_cast<unsigned>(DisplayWidth(d, platform_.screen())),
                              static_cast<unsigned>(DisplayHeight(d, platform_.screen())));
            post_window_state(window_, true, false);
        } else if (!add && manual_maximized_) {
            manual_maximized_ = false;
            XMoveResizeWindow(d, xid_, restore_x_, restore_y_, static_cast<unsigned>(restore_w_),
                              static_cast<unsigned>(restore_h_));
            post_window_state(window_, false, false);
        }
        XFlush(d);
        return;
    }
    XEvent ev{};
    ev.xclient.type = ClientMessage;
    ev.xclient.window = xid_;
    ev.xclient.message_type = platform_.net_wm_state;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = add ? 1 : 0; // _NET_WM_STATE_ADD / REMOVE
    ev.xclient.data.l[1] = static_cast<long>(platform_.net_wm_state_max_vert);
    ev.xclient.data.l[2] = static_cast<long>(platform_.net_wm_state_max_horz);
    ev.xclient.data.l[3] = 1; // source: application
    XSendEvent(d, platform_.root(), False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XFlush(d);
}

void X11Window::maximize() { set_wm_state(true); }

void X11Window::restore() {
    if (window_->minimized) {
        Display *d = platform_.display();
        // ICCCM: mapping an iconic window asks the WM to show it again. Some
        // WMs (mutter, kwin) only de-iconify on an EWMH activation request,
        // so send that as well (source 1: application).
        XMapRaised(d, xid_);
        if (platform_.has_wm()) {
            XEvent ev{};
            ev.xclient.type = ClientMessage;
            ev.xclient.window = xid_;
            ev.xclient.message_type = platform_.net_active_window;
            ev.xclient.format = 32;
            ev.xclient.data.l[0] = 1;
            ev.xclient.data.l[1] = CurrentTime;
            XSendEvent(d, platform_.root(), False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
        }
        XFlush(d);
        // A window minimized while maximized comes back maximized.
        return;
    }
    set_wm_state(false);
}

void X11Window::describe_surface(vx_surface_desc &surface) const {
    surface.kind = VX_SURFACE_X11;
    surface.native_display = platform_.display();
    surface.native_window = reinterpret_cast<void *>(static_cast<uintptr_t>(xid_));
}

void X11Window::rescale(float scale) {
    if (window_->maximized) {
        // Still fills the screen: same pixels, fewer or more logical units.
        post_scale(window_, scale, window_->pixel_width, window_->pixel_height);
        apply_size_hints();
        return;
    }
    // Keep the logical size; the physical size follows the new scale.
    const int32_t lw = window_->width;
    const int32_t lh = window_->height;
    post_scale(window_, scale, to_physical(lw, scale), to_physical(lh, scale));
    apply_size_hints();
    XResizeWindow(platform_.display(), xid_, static_cast<unsigned>(to_physical(lw, scale)),
                  static_cast<unsigned>(to_physical(lh, scale)));
}

void X11Window::read_wm_state() {
    Atom type = 0;
    int format = 0;
    unsigned long count = 0;
    unsigned long after = 0;
    unsigned char *data = nullptr;
    bool vert = false;
    bool horz = false;
    bool hidden = false;
    if (XGetWindowProperty(platform_.display(), xid_, platform_.net_wm_state, 0, 64, False,
                           XA_ATOM, &type, &format, &count, &after, &data) == Success &&
        data != nullptr) {
        const auto *atoms = reinterpret_cast<const Atom *>(data);
        for (unsigned long i = 0; i < count; ++i) {
            vert = vert || atoms[i] == platform_.net_wm_state_max_vert;
            horz = horz || atoms[i] == platform_.net_wm_state_max_horz;
            hidden = hidden || atoms[i] == platform_.net_wm_state_hidden;
        }
        XFree(data);
    }
    post_window_state(window_, vert && horz, hidden);
}

// Where the client area is on the root window. One round trip; only called
// for events that can move it (map, reparent, a real ConfigureNotify while
// inside a window manager frame, whose x/y are frame-relative).
void X11Window::query_origin() {
    Window child = 0;
    int x = 0;
    int y = 0;
    if (XTranslateCoordinates(platform_.display(), xid_, platform_.root(), 0, 0, &x, &y, &child) != False) {
        origin_x_ = x;
        origin_y_ = y;
    }
}

void X11Window::read_frame_extents() {
    Atom type = 0;
    int format = 0;
    unsigned long count = 0;
    unsigned long after = 0;
    unsigned char *data = nullptr;
    long extents[4] = {0, 0, 0, 0};
    if (XGetWindowProperty(platform_.display(), xid_, platform_.net_frame_extents, 0, 4, False, XA_CARDINAL,
                           &type, &format, &count, &after, &data) == Success &&
        data != nullptr) {
        if (format == 32 && count == 4) {
            const auto *values = reinterpret_cast<const long *>(data); // format 32 = long
            for (int i = 0; i < 4; ++i) {
                extents[i] = std::clamp(values[i], 0L, 4096L);
            }
        }
        XFree(data);
    }
    std::copy(std::begin(extents), std::end(extents), std::begin(frame_));
}

void X11Window::publish_screen_bounds() {
    const vx_irect client{origin_x_, origin_y_, window_->pixel_width, window_->pixel_height};
    const auto left = static_cast<int32_t>(frame_[0]);
    const auto right = static_cast<int32_t>(frame_[1]);
    const auto top = static_cast<int32_t>(frame_[2]);
    const auto bottom = static_cast<int32_t>(frame_[3]);
    const vx_irect frame{client.x - left, client.y - top, client.width + left + right,
                         client.height + top + bottom};
    post_screen_bounds(window_, client, frame);
}

void X11Window::update_cursor(uint32_t region) {
    const uint32_t shape = region <= VX_HIT_BOTTOM_RIGHT ? region : static_cast<uint32_t>(VX_HIT_CLIENT);
    if (shape != cursor_region_) {
        cursor_region_ = shape;
        XDefineCursor(platform_.display(), xid_, platform_.cursor(shape));
    }
}

void X11Window::begin_wm_drag(uint32_t region, const XButtonEvent &e) {
    Display *d = platform_.display();
    if (platform_.has_wm()) {
        XUngrabPointer(d, CurrentTime);
        XEvent ev{};
        ev.xclient.type = ClientMessage;
        ev.xclient.window = xid_;
        ev.xclient.message_type = platform_.net_wm_moveresize;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = e.x_root;
        ev.xclient.data.l[1] = e.y_root;
        ev.xclient.data.l[2] = moveresize_direction(region);
        ev.xclient.data.l[3] = static_cast<long>(e.button);
        ev.xclient.data.l[4] = 1; // source: application
        XSendEvent(d, platform_.root(), False, SubstructureRedirectMask | SubstructureNotifyMask,
                   &ev);
        XFlush(d);
        return;
    }
    Window child = 0;
    XTranslateCoordinates(d, xid_, platform_.root(), 0, 0, &drag_x_, &drag_y_, &child);
    drag_root_x_ = e.x_root;
    drag_root_y_ = e.y_root;
    drag_w_ = window_->pixel_width;
    drag_h_ = window_->pixel_height;
    manual_region_ = region;
    manual_drag_ = true;
}

void X11Window::handle(XEvent &ev) {
    Display *d = platform_.display();
    switch (ev.type) {
    case ConfigureNotify:
        post_resize(window_, ev.xconfigure.width, ev.xconfigure.height);
        if (ev.xconfigure.send_event != False || !reparented_) {
            // Synthetic (ICCCM 4.1.5: the window manager moved the frame,
            // root coordinates) or a direct child of the root: x/y are
            // already root-relative, no round trip needed.
            origin_x_ = ev.xconfigure.x + ev.xconfigure.border_width;
            origin_y_ = ev.xconfigure.y + ev.xconfigure.border_width;
        } else {
            query_origin(); // frame-relative x/y
        }
        publish_screen_bounds();
        break;
    case ReparentNotify:
        // Window managers reparent into a frame on map (and back to the
        // root when they exit).
        reparented_ = ev.xreparent.parent != platform_.root();
        query_origin();
        publish_screen_bounds();
        break;
    case Expose:
        post_damage(window_, vx_irect{ev.xexpose.x, ev.xexpose.y, ev.xexpose.width,
                                      ev.xexpose.height});
        break;
    case MapNotify:
        post_window_state(window_, window_->maximized, false);
        query_origin(); // placed by the window manager
        publish_screen_bounds();
        break;
    case UnmapNotify:
        post_window_state(window_, window_->maximized, true);
        break;
    case FocusIn:
    case FocusOut:
        if (ev.xfocus.mode == NotifyNormal || ev.xfocus.mode == NotifyWhileGrabbed) {
            post_focus(window_, ev.type == FocusIn);
            update_ic_focus();
        }
        break;
    case PropertyNotify:
        if (ev.xproperty.atom == platform_.net_wm_state) {
            read_wm_state();
        } else if (ev.xproperty.atom == platform_.net_frame_extents) {
            read_frame_extents();
            publish_screen_bounds();
        }
        break;
    case ClientMessage:
        if (ev.xclient.message_type == platform_.wm_protocols &&
            static_cast<Atom>(ev.xclient.data.l[0]) == platform_.wm_delete_window) {
            post_close_request(window_);
        }
        break;
    case LeaveNotify:
        if (ev.xcrossing.mode == NotifyNormal) {
            post_event(window_, make_event(window_, VX_EVENT_MOUSE_LEAVE));
        }
        break;
    case MotionNotify: {
        if (pending_wm_move_) {
            const int slop = std::max(2, to_physical(4, window_->dpi_scale));
            if ((ev.xmotion.state & Button1Mask) == 0U) {
                pending_wm_move_ = false; // released outside our view
            } else if (std::abs(ev.xmotion.x_root - pending_press_.x_root) > slop ||
                       std::abs(ev.xmotion.y_root - pending_press_.y_root) > slop) {
                // A real drag: hand it to the window manager from where it
                // started, so the window keeps its offset to the pointer.
                pending_wm_move_ = false;
                begin_wm_drag(VX_HIT_CAPTION, pending_press_);
                break;
            }
        }
        if (manual_drag_) {
            const int dx = ev.xmotion.x_root - drag_root_x_;
            const int dy = ev.xmotion.y_root - drag_root_y_;
            int x = drag_x_;
            int y = drag_y_;
            int w = drag_w_;
            int h = drag_h_;
            const uint32_t r = manual_region_;
            if (r == VX_HIT_CAPTION) {
                x += dx;
                y += dy;
            }
            if (r == VX_HIT_LEFT || r == VX_HIT_TOP_LEFT || r == VX_HIT_BOTTOM_LEFT) {
                x += dx;
                w -= dx;
            }
            if (r == VX_HIT_RIGHT || r == VX_HIT_TOP_RIGHT || r == VX_HIT_BOTTOM_RIGHT) {
                w += dx;
            }
            if (r == VX_HIT_TOP || r == VX_HIT_TOP_LEFT || r == VX_HIT_TOP_RIGHT) {
                y += dy;
                h -= dy;
            }
            if (r == VX_HIT_BOTTOM || r == VX_HIT_BOTTOM_LEFT || r == VX_HIT_BOTTOM_RIGHT) {
                h += dy;
            }
            const float s = window_->dpi_scale;
            w = std::max(w, to_physical(kMinLogicalWidth, s));
            h = std::max(h, to_physical(kMinLogicalHeight, s));
            XMoveResizeWindow(d, xid_, x, y, static_cast<unsigned>(w), static_cast<unsigned>(h));
            break;
        }
        const vx_point p = logical(ev.xmotion.x, ev.xmotion.y);
        if ((ev.xmotion.state & (Button1Mask | Button2Mask | Button3Mask)) == 0U) {
            update_cursor(hit_test(window_, p));
        }
        vx_event out = make_event(window_, VX_EVENT_MOUSE_MOVE);
        out.data.mouse.position = p;
        out.data.mouse.modifiers = x_modifiers(ev.xmotion.state);
        post_event(window_, out);
        break;
    }
    case ButtonPress:
    case ButtonRelease: {
        const XButtonEvent &e = ev.xbutton;
        const bool pressed = ev.type == ButtonPress;
        if (e.button >= 4 && e.button <= 7) {
            if (pressed) {
                vx_event out = make_event(window_, VX_EVENT_MOUSE_WHEEL);
                out.data.wheel.delta_y = e.button == 4 ? 1.0f : (e.button == 5 ? -1.0f : 0.0f);
                out.data.wheel.delta_x = e.button == 7 ? 1.0f : (e.button == 6 ? -1.0f : 0.0f);
                out.data.wheel.modifiers = x_modifiers(e.state);
                post_event(window_, out);
            }
            break;
        }
        const uint32_t button = e.button == Button1   ? VX_MOUSE_LEFT
                                : e.button == Button3 ? VX_MOUSE_RIGHT
                                                      : VX_MOUSE_MIDDLE;
        const vx_point p = logical(e.x, e.y);
        if (!pressed) {
            if (manual_drag_ && button == VX_MOUSE_LEFT) {
                manual_drag_ = false;
                break;
            }
            if (pending_wm_move_ && button == VX_MOUSE_LEFT) {
                pending_wm_move_ = false; // a click on the title bar, not a drag
                break;                    // its press was not delivered either
            }
            const uint32_t pressed_region = pressed_button_region_;
            pressed_button_region_ = VX_HIT_CLIENT;
            if (button == VX_MOUSE_LEFT && pressed_region >= VX_HIT_MINIMIZE &&
                pressed_region == hit_test(window_, p)) {
                if (pressed_region == VX_HIT_MINIMIZE) {
                    minimize();
                } else if (pressed_region == VX_HIT_MAXIMIZE) {
                    window_->maximized ? restore() : maximize();
                } else {
                    post_close_request(window_);
                }
            }
        }
        uint32_t clicks = 0;
        if (pressed) {
            const int64_t t = now_ms();
            const int slop = std::max(2, to_physical(4, window_->dpi_scale));
            clicks = (button == last_press_button_ && t - last_press_ms_ <= kDoubleClickMs &&
                      std::abs(e.x - last_press_x_) <= slop && std::abs(e.y - last_press_y_) <= slop)
                         ? 2U
                         : 1U;
            last_press_ms_ = clicks == 2U ? 0 : t;
            last_press_button_ = button;
            last_press_x_ = e.x;
            last_press_y_ = e.y;
            if (button == VX_MOUSE_LEFT) {
                const uint32_t region = hit_test(window_, p);
                if (region == VX_HIT_CAPTION) {
                    pending_wm_move_ = false;
                    if (clicks == 2U && (window_->flags & VX_WINDOW_RESIZABLE) != 0U) {
                        window_->maximized ? restore() : maximize();
                    } else if (platform_.has_wm()) {
                        // Ask the window manager to move the window only
                        // once the pointer drags (as GTK does). Sent on the
                        // press, _NET_WM_MOVERESIZE gives the window manager
                        // a pointer grab even for a plain click, and the
                        // second press of a quick double-click could then
                        // reach the window manager instead of us (seen with
                        // openbox on a slow VM: maximize one click behind).
                        pending_wm_move_ = true;
                        pending_press_ = e;
                    } else {
                        begin_wm_drag(region, e);
                    }
                    break; // non-client press: not delivered to the app
                }
                if (is_edge(region)) {
                    begin_wm_drag(region, e);
                    break;
                }
                if (region >= VX_HIT_MINIMIZE) {
                    pressed_button_region_ = region;
                }
            }
        }
        vx_event out = make_event(window_, VX_EVENT_MOUSE_BUTTON);
        out.data.mouse.position = p;
        out.data.mouse.button = button;
        out.data.mouse.pressed = pressed;
        out.data.mouse.clicks = clicks;
        out.data.mouse.modifiers = x_modifiers(e.state);
        post_event(window_, out);
        break;
    }
    case KeyPress:
    case KeyRelease: {
        const unsigned int code = ev.xkey.keycode;
        const bool pressed = ev.type == KeyPress;
        vx_event out = make_event(window_, VX_EVENT_KEY);
        out.data.key.scancode = code;
        out.data.key.keycode = code >= 8 ? key_from_evdev(code - 8U) : 0U;
        out.data.key.pressed = pressed;
        out.data.key.repeat = pressed && code < 256 && keys_down_.test(code);
        out.data.key.modifiers = x_modifiers(ev.xkey.state);
        if (code < 256) {
            keys_down_.set(code, pressed);
        }
        post_event(window_, out);
        if (pressed) {
            lookup_text(ev.xkey);
        }
        break;
    }
    default:
        break;
    }
}

} // namespace

std::unique_ptr<Platform> create_x11_platform() {
    auto platform = std::make_unique<X11Platform>();
    if (!platform->init()) {
        return nullptr;
    }
    return platform;
}

} // namespace vexel::window

#else // !VEXEL_HAVE_X11

namespace vexel::window {
std::unique_ptr<Platform> create_x11_platform() { return nullptr; }
} // namespace vexel::window

#endif
