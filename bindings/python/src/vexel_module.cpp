// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// nanobind module `vexel._vexel`: Framework mode (Layer 2) for Python.
//
//   import vexel
//   app = vexel.App("Demo")
//   win = vexel.Window(app, "Demo", 640, 480)
//   tabs = win.root.add(vexel.Kind.TAB_VIEW)
//   page = tabs.add_page("General")
//   page.add(vexel.Kind.BUTTON, "Save").on_activate(lambda w: print("saved"))
//   app.run()
//
// Built strictly on the public C11 headers (include/vexel/*.h).
//
// GIL rules: every call that lays out, paints, publishes accessibility or
// blocks on events (App.run, Window.update, the event-injection helpers)
// runs under nb::gil_scoped_release; C callbacks into Python (signals,
// timers, shortcuts, list and table cells) take the GIL back with
// nb::gil_scoped_acquire. An exception raised in a callback is kept and
// re-raised from the call that triggered it (App.run stops first).
//
// Lifetime: the App owns every window and widget (as in C). Window and
// Widget objects keep their App alive; a Widget whose C widget was
// destroyed (Widget.destroy, Window.destroy, a removed tooltip) raises
// RuntimeError instead of touching freed memory.

#include <nanobind/nanobind.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/tuple.h>
#include <nanobind/stl/vector.h>

#include <vexel/vexel.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nb = nanobind;

namespace {

// ---- errors ----------------------------------------------------------------------------

const char *result_name(vx_result r) {
    switch (r) {
    case VX_ERROR_INVALID_ARGUMENT:
        return "invalid argument";
    case VX_ERROR_OUT_OF_MEMORY:
        return "out of memory";
    case VX_ERROR_NOT_FOUND:
        return "not found";
    case VX_ERROR_UNSUPPORTED:
        return "unsupported";
    case VX_ERROR_INVALID_STATE:
        return "invalid state";
    case VX_ERROR_CANCELLED:
        return "cancelled";
    case VX_ERROR_LIMIT_REACHED:
        return "limit reached";
    default:
        return "error";
    }
}

void check(vx_result r, const char *what) {
    if (r == VX_OK) {
        return;
    }
    const std::string msg = std::string(what) + ": " + result_name(r) + " (" + std::to_string(r) + ")";
    if (r == VX_ERROR_INVALID_ARGUMENT || r == VX_ERROR_UNSUPPORTED) {
        throw nb::value_error(msg.c_str());
    }
    if (r == VX_ERROR_NOT_FOUND) {
        throw nb::key_error(msg.c_str());
    }
    throw std::runtime_error(msg);
}

// snprintf-style C getters -> std::string.
template <typename Fn> std::string read_text(Fn &&get) {
    char small[256];
    const size_t n = get(small, sizeof(small));
    if (n < sizeof(small)) {
        return std::string(small, n);
    }
    std::string big(n + 1, '\0');
    get(big.data(), big.size());
    big.resize(n);
    return big;
}

size_t copy_out(const std::string &s, char *buffer, size_t size) {
    if (buffer != nullptr && size > 0) {
        size_t n = std::min(s.size(), size - 1);
        while (n > 0 && n < s.size() && (static_cast<unsigned char>(s[n]) & 0xC0U) == 0x80U) {
            --n; // cut at a code point
        }
        std::memcpy(buffer, s.data(), n);
        buffer[n] = '\0';
    }
    return s.size();
}

// ---- App ------------------------------------------------------------------------------

class App;

// A Python callable the C side calls back. Owned by its App.
struct Callback {
    App *app = nullptr;
    nb::object fn;
    nb::object fn2; // a second callable where a C API takes two (drag source: provide, finished)
};

class App {
  public:
    App(const std::string &name, uint32_t chrome, const std::string &theme) {
        vx_app_desc d{};
        d.struct_size = sizeof(d);
        d.name = name.c_str();
        d.chrome = chrome;
        d.theme = theme.empty() ? nullptr : theme.c_str();
        check(vx_app_create(&d, &app_), "vx_app_create");
    }
    ~App() { destroy(); }
    App(const App &) = delete;
    App &operator=(const App &) = delete;

    vx_app *get() const {
        if (app_ == nullptr) {
            throw std::runtime_error("the App was destroyed");
        }
        return app_;
    }
    bool alive() const { return app_ != nullptr; }

    // Windows made with vexel.Window(...): they stay allocated, closed or
    // not, until Window.destroy() or the App goes. Every other window (a
    // pop-out, a built-in dialog) the App frees once it closes.
    std::unordered_set<const vx_ui_window *> user_windows;

    void destroy() {
        if (app_ != nullptr) {
            vx_app_destroy(app_);
            app_ = nullptr;
        }
        live_.clear();
        user_windows.clear();
        callbacks_.clear(); // after the C objects that call them are gone
    }

    int32_t run() {
        vx_app *a = get();
        int32_t code = 0;
        running_ = true;
        {
            nb::gil_scoped_release release;
            code = vx_app_run(a);
        }
        running_ = false;
        raise_pending();
        return code;
    }
    void quit(int32_t code) { vx_app_quit(get(), code); }

    Callback *keep(nb::object fn) {
        auto cb = std::make_unique<Callback>();
        cb->app = this;
        cb->fn = std::move(fn);
        callbacks_.push_back(std::move(cb));
        return callbacks_.back().get();
    }

    // Called with the GIL held, from a C callback.
    void callback_failed(nb::python_error &e) {
        if (!pending_) {
            pending_ = std::make_unique<nb::python_error>(std::move(e));
            if (app_ != nullptr && running_) {
                vx_app_quit(app_, 1); // stop App.run; re-raised there
            }
        }
    }
    void raise_pending() {
        if (pending_) {
            std::unique_ptr<nb::python_error> e = std::move(pending_);
            throw nb::python_error(std::move(*e));
        }
    }

    // Widgets known to Python, with a generation so a reused address is
    // never mistaken for the old widget.
    uint64_t track(vx_widget *w) {
        auto it = live_.find(w);
        if (it != live_.end()) {
            return it->second;
        }
        const uint64_t gen = ++generation_;
        live_.emplace(w, gen);
        return gen;
    }
    bool is_live(vx_widget *w, uint64_t gen) const {
        auto it = live_.find(w);
        return app_ != nullptr && it != live_.end() && it->second == gen;
    }
    void clear() { destroy(); }

    // Garbage collector support: callbacks may refer back to widgets, and
    // widgets keep the App alive.
    int traverse(visitproc visit, void *arg) const {
        for (const auto &cb : callbacks_) {
            Py_VISIT(cb->fn.ptr());
            Py_VISIT(cb->fn2.ptr());
        }
        return 0;
    }

    // Before a C widget is destroyed: forget it and its descendants.
    void forget_tree(vx_widget *w) {
        const size_t n = vx_widget_child_count(w);
        for (size_t i = 0; i < n; ++i) {
            forget_tree(vx_widget_child_at(w, i));
        }
        live_.erase(w);
    }

  private:
    vx_app *app_ = nullptr;
    std::vector<std::unique_ptr<Callback>> callbacks_;
    std::unique_ptr<nb::python_error> pending_;
    bool running_ = false;
    std::unordered_map<vx_widget *, uint64_t> live_;
    uint64_t generation_ = 0;
};

// Run a Python callable from C: GIL taken, errors kept for later.
template <typename F> void call_python(Callback *cb, F &&invoke) {
    nb::gil_scoped_acquire acquire;
    try {
        invoke();
    } catch (nb::python_error &e) {
        cb->app->callback_failed(e);
    } catch (const std::exception &e) {
        nb::python_error err = [&] {
            PyErr_SetString(PyExc_RuntimeError, e.what());
            return nb::python_error();
        }();
        cb->app->callback_failed(err);
    }
}

void task_trampoline(vx_app *, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    call_python(cb, [&] { cb->fn(); });
}

// ---- Widget ------------------------------------------------------------------------------

class Widget {
  public:
    Widget(nb::object app_obj, App *app, vx_widget *w) : app_obj_(std::move(app_obj)), app_(app), w_(w) {
        gen_ = app_->track(w);
    }

    vx_widget *get() const {
        if (!alive()) {
            throw std::runtime_error("this widget was destroyed");
        }
        return w_;
    }
    App *app() const { return app_; }
    const nb::object &app_obj() const { return app_obj_; }
    bool alive() const { return app_obj_.is_valid() && app_->is_live(w_, gen_); }
    int traverse(visitproc visit, void *arg) const {
        Py_VISIT(app_obj_.ptr());
        return 0;
    }
    void clear() { app_obj_.reset(); }
    uintptr_t id() const { return reinterpret_cast<uintptr_t>(w_); }

    Widget wrap(vx_widget *w) const { return Widget(app_obj_, app_, w); }
    std::optional<Widget> wrap_or_none(vx_widget *w) const {
        if (w == nullptr) {
            return std::nullopt;
        }
        return wrap(w);
    }

    void destroy() {
        vx_widget *w = get();
        app_->forget_tree(w);
        vx_widget_destroy(w);
    }

  private:
    nb::object app_obj_;
    App *app_;
    vx_widget *w_;
    uint64_t gen_ = 0;
};

void widget_trampoline(vx_widget *widget, uint32_t, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    call_python(cb, [&] {
        // The App's Python object is alive while its widgets call back.
        nb::handle app_obj = nb::find(cb->app);
        cb->fn(Widget(nb::borrow(app_obj), cb->app, widget));
    });
}

size_t list_trampoline(size_t index, char *buffer, size_t size, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    std::string out;
    call_python(cb, [&] { out = nb::cast<std::string>(nb::str(cb->fn(index))); });
    return copy_out(out, buffer, size);
}

size_t table_trampoline(size_t row, size_t col, char *buffer, size_t size, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    std::string out;
    call_python(cb, [&] { out = nb::cast<std::string>(nb::str(cb->fn(row, col))); });
    return copy_out(out, buffer, size);
}

bool shortcut_trampoline(vx_ui_window *, uint32_t, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    bool handled = true;
    call_python(cb, [&] {
        nb::object r = cb->fn();
        handled = r.is_none() || nb::cast<bool>(r);
    });
    return handled;
}

// ---- accessibility snapshot --------------------------------------------------------------

nb::dict a11y_info(const vx_a11y_node *n) {
    nb::dict d;
    d["id"] = vx_a11y_node_get_id(n);
    d["role"] = vx_a11y_node_get_role(n);
    d["label"] = read_text([&](char *b, size_t s) { return vx_a11y_node_get_label(n, b, s); });
    d["value"] = read_text([&](char *b, size_t s) { return vx_a11y_node_get_value(n, b, s); });
    d["description"] = read_text([&](char *b, size_t s) { return vx_a11y_node_get_description(n, b, s); });
    d["state"] = vx_a11y_node_get_state(n);
    d["level"] = vx_a11y_node_get_level(n);
    d["shortcut"] = read_text([&](char *b, size_t s) { return vx_a11y_node_get_keyboard_shortcut(n, b, s); });
    uint32_t row = 0;
    uint32_t col = 0;
    if (vx_a11y_node_get_table_index(n, &row, &col) == VX_OK) {
        d["row_index"] = row;
        d["column_index"] = col;
    }
    double v = 0.0;
    if (vx_a11y_node_get_numeric_value(n, &v) == VX_OK) {
        d["numeric_value"] = v;
    }
    nb::list children;
    for (size_t i = 0; i < vx_a11y_node_child_count(n); ++i) {
        children.append(vx_a11y_node_get_id(vx_a11y_node_child_at(n, i)));
    }
    d["children"] = children;
    return d;
}

void collect_a11y(const vx_a11y_node *n, nb::list &out) {
    for (size_t i = 0; i < vx_a11y_node_child_count(n); ++i) {
        const vx_a11y_node *c = vx_a11y_node_child_at(n, i);
        nb::dict d = a11y_info(c);
        d["parent"] = vx_a11y_node_get_id(n);
        out.append(d);
        collect_a11y(c, out);
    }
}

// ---- Window -------------------------------------------------------------------------------

vx_event make_event(uint32_t type) {
    vx_event e{};
    e.struct_size = sizeof(e);
    e.type = type;
    return e;
}

class Window {
  public:
    Window(nb::object app_obj, const std::string &title, int32_t width, int32_t height, uint32_t chrome, bool hidden)
        : app_obj_(std::move(app_obj)), app_(nb::cast<App *>(app_obj_)) {
        vx_ui_window_desc d{};
        d.struct_size = sizeof(d);
        d.title = title.c_str();
        d.width = width;
        d.height = height;
        d.chrome = chrome;
        d.flags = VX_WINDOW_RESIZABLE | (hidden ? static_cast<uint32_t>(VX_WINDOW_HIDDEN) : 0U);
        vx_ui_window *w = nullptr;
        {
            nb::gil_scoped_release release;
            const vx_result r = vx_ui_window_create(app_->get(), &d, &w);
            if (r != VX_OK) {
                nb::gil_scoped_acquire acquire;
                check(r, "vx_ui_window_create");
            }
        }
        win_ = w;
        app_->user_windows.insert(w);
    }

    // Still one of the app's open windows (vx_app_window_* list only those).
    bool is_open() const {
        if (win_ == nullptr || !app_obj_.is_valid() || !app_->alive()) {
            return false;
        }
        vx_app *a = app_->get();
        for (size_t i = 0; i < vx_app_window_count(a); ++i) {
            if (vx_app_window_at(a, i) == win_) {
                return true;
            }
        }
        return false;
    }

    // A window the App made itself (pop-out, built-in dialog).
    Window(nb::object app_obj, App *app, vx_ui_window *w) : app_obj_(std::move(app_obj)), app_(app), win_(w) {}

    int traverse(visitproc visit, void *arg) const {
        Py_VISIT(app_obj_.ptr());
        return 0;
    }
    void clear() {
        app_obj_.reset();
        win_ = nullptr;
    }
    App *app() const { return app_; }
    const nb::object &app_obj() const { return app_obj_; }
    uintptr_t id() const { return reinterpret_cast<uintptr_t>(win_); }

    vx_ui_window *get() const {
        if (win_ == nullptr || !app_obj_.is_valid() || !app_->alive()) {
            throw std::runtime_error("this window was destroyed");
        }
        // The App frees a closed window (a docked pop-out, an answered
        // dialog) on its own: never hand out a pointer it may have freed.
        if (app_->user_windows.count(win_) == 0 && !is_open()) {
            throw std::runtime_error("this window was closed");
        }
        return win_;
    }
    Widget root() const { return Widget(app_obj_, app_, vx_ui_window_root(get())); }

    void destroy() {
        vx_ui_window *w = get();
        app_->forget_tree(vx_ui_window_root(w));
        vx_ui_window_destroy(w);
        app_->user_windows.erase(w);
        win_ = nullptr;
    }
    void show() { check(vx_ui_window_show(get()), "vx_ui_window_show"); }
    void update() {
        if (!is_open()) {
            return; // closed by the input just sent (a dialog answered, a pop-out docked)
        }
        vx_ui_window *w = get();
        vx_result r = VX_OK;
        {
            nb::gil_scoped_release release; // layout, paint, a11y publish
            r = vx_ui_window_update(w);
        }
        app_->raise_pending();
        check(r, "vx_ui_window_update");
    }
    void set_title(const std::string &t) { check(vx_ui_window_set_title(get(), t.c_str()), "set_title"); }
    void set_chrome(uint32_t c) { check(vx_ui_window_set_chrome(get(), c), "set_chrome"); }
    uint32_t chrome() const { return vx_ui_window_get_chrome(get()); }
    std::string theme() const { return vx_ui_window_theme(get()); }
    std::optional<Widget> focus() const {
        vx_widget *f = vx_ui_window_get_focus(get());
        if (f == nullptr) {
            return std::nullopt;
        }
        return Widget(app_obj_, app_, f);
    }
    void focus_next(bool backward) {
        check(vx_ui_window_focus_next(get(), backward), "focus_next");
        app_->raise_pending();
    }
    uint32_t add_shortcut(uint32_t key, uint32_t mods, nb::object fn) {
        Callback *cb = app_->keep(std::move(fn));
        uint32_t id = 0;
        check(vx_ui_window_add_shortcut(get(), key, mods, shortcut_trampoline, cb, &id), "add_shortcut");
        return id;
    }
    void remove_shortcut(uint32_t id) { check(vx_ui_window_remove_shortcut(get(), id), "remove_shortcut"); }

    // ---- input injection (tests, automation, embedding) ----
    bool dispatch(const vx_event &e) {
        if (!is_open()) {
            return false; // e.g. the key release after a press that closed it
        }
        vx_ui_window *w = get();
        bool consumed = false;
        {
            nb::gil_scoped_release release;
            consumed = vx_ui_window_dispatch_event(w, &e);
        }
        app_->raise_pending();
        return consumed;
    }
    bool key_event(uint32_t keycode, bool pressed, uint32_t mods) {
        vx_event e = make_event(VX_EVENT_KEY);
        e.data.key.keycode = keycode;
        e.data.key.pressed = pressed;
        e.data.key.modifiers = mods;
        return dispatch(e);
    }
    bool key(uint32_t keycode, uint32_t mods) {
        const bool consumed = key_event(keycode, true, mods);
        key_event(keycode, false, mods);
        update();
        return consumed;
    }
    void type_text(const std::string &text) {
        // One event per code point group that fits the event's buffer.
        size_t i = 0;
        while (i < text.size()) {
            size_t n = std::min<size_t>(text.size() - i, 15);
            while (n > 0 && i + n < text.size() && (static_cast<unsigned char>(text[i + n]) & 0xC0U) == 0x80U) {
                --n;
            }
            if (n == 0) {
                break;
            }
            vx_event e = make_event(VX_EVENT_TEXT_INPUT);
            std::memcpy(e.data.text.utf8, text.data() + i, n);
            e.data.text.utf8[n] = '\0';
            dispatch(e);
            i += n;
        }
        update();
    }
    void mouse_move(float x, float y) {
        vx_event m = make_event(VX_EVENT_MOUSE_MOVE);
        m.data.mouse.position = vx_point{x, y};
        dispatch(m);
        update();
    }
    void click(float x, float y, uint32_t button, uint32_t clicks) {
        vx_event m = make_event(VX_EVENT_MOUSE_MOVE);
        m.data.mouse.position = vx_point{x, y};
        dispatch(m);
        vx_event b = make_event(VX_EVENT_MOUSE_BUTTON);
        b.data.mouse.position = vx_point{x, y};
        b.data.mouse.button = button;
        b.data.mouse.clicks = clicks;
        b.data.mouse.pressed = true;
        dispatch(b);
        b.data.mouse.pressed = false;
        dispatch(b);
        update();
    }

    // ---- accessibility ----
    std::optional<nb::dict> a11y_focus() const {
        vx_a11y_tree *t = vx_ui_window_a11y_tree(get());
        const vx_a11y_node *n = vx_a11y_tree_find(t, vx_a11y_tree_get_focus(t));
        if (n == nullptr) {
            return std::nullopt;
        }
        return a11y_info(n);
    }
    nb::list a11y_nodes() const {
        nb::list out;
        vx_a11y_tree *t = vx_ui_window_a11y_tree(get());
        const vx_a11y_node *root = vx_a11y_tree_root(t);
        nb::dict d = a11y_info(root);
        d["parent"] = nb::none();
        out.append(d);
        collect_a11y(root, out);
        return out;
    }
    void a11y_action(uint64_t node_id, uint32_t action, std::optional<std::string> value) {
        vx_a11y_action_request r{};
        r.struct_size = sizeof(r);
        r.action = action;
        r.target = node_id;
        r.value_utf8 = value ? value->c_str() : nullptr;
        check(vx_a11y_tree_dispatch_action(vx_ui_window_a11y_tree(get()), &r), "a11y_action");
        update();
    }
    nb::dict frame_stats() const {
        vx_ui_frame_stats s{};
        s.struct_size = sizeof(s);
        check(vx_ui_window_get_frame_stats(get(), &s), "frame_stats");
        nb::dict d;
        d["frames"] = s.frames;
        d["last_frame_ms"] = s.last_frame_ms;
        d["worst_frame_ms"] = s.worst_frame_ms;
        d["last_layout_ms"] = s.last_layout_ms;
        d["last_widgets_painted"] = s.last_widgets_painted;
        return d;
    }

  private:
    nb::object app_obj_;
    App *app_;
    vx_ui_window *win_ = nullptr;
};

// ---- Widget methods ----------------------------------------------------------------------

Widget add_child(Widget &self, uint32_t kind, std::optional<std::string> text) {
    vx_widget *out = nullptr;
    check(vx_widget_create(self.get(), kind, &out), "vx_widget_create");
    if (text) {
        check(vx_widget_set_text(out, text->c_str()), "vx_widget_set_text");
    }
    return self.wrap(out);
}

uint32_t connect(Widget &self, uint32_t signal, nb::object fn) {
    if (!PyCallable_Check(fn.ptr())) {
        throw nb::type_error("callback must be callable");
    }
    Callback *cb = self.app()->keep(std::move(fn));
    uint32_t id = 0;
    check(vx_widget_connect(self.get(), signal, widget_trampoline, cb, &id), "vx_widget_connect");
    return id;
}


// ---- Phase 5: windows, pop-outs, drag and drop, dialogs ---------------------------------

std::optional<Window> wrap_window(const nb::object &app_obj, App *app, vx_ui_window *w) {
    if (w == nullptr) {
        return std::nullopt;
    }
    return Window(app_obj, app, w);
}

// Drag source: fn = provide(widget) -> None | (text, files, actions);
// fn2 = finished(widget, action) or None.
bool drag_provide_trampoline(vx_widget *source, vx_drag_data *data, uint32_t *actions, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    // Copied by the framework right after this returns.
    static thread_local std::string text;
    static thread_local std::vector<std::string> files;
    static thread_local std::vector<const char *> ptrs;
    bool start = false;
    call_python(cb, [&] {
        nb::handle app_obj = nb::find(cb->app);
        nb::object r = cb->fn(Widget(nb::borrow(app_obj), cb->app, source));
        if (r.is_none()) {
            return;
        }
        auto t = nb::cast<std::tuple<std::optional<std::string>, std::optional<std::vector<std::string>>, uint32_t>>(r);
        files = std::get<1>(t).value_or(std::vector<std::string>());
        ptrs.clear();
        for (const std::string &f : files) {
            ptrs.push_back(f.c_str());
        }
        data->files = ptrs.empty() ? nullptr : ptrs.data();
        data->file_count = static_cast<uint32_t>(ptrs.size());
        if (std::get<0>(t)) {
            text = *std::get<0>(t);
            data->text = text.c_str();
            data->text_length = text.size();
        }
        *actions = std::get<2>(t);
        start = true;
    });
    return start;
}

void drag_finished_trampoline(vx_widget *source, uint32_t action, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    if (!cb->fn2.is_valid() || cb->fn2.is_none()) {
        return;
    }
    call_python(cb, [&] {
        nb::handle app_obj = nb::find(cb->app);
        cb->fn2(Widget(nb::borrow(app_obj), cb->app, source), action);
    });
}

uint32_t drop_trampoline(vx_widget *target, const vx_drop_event *ev, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    uint32_t answer = VX_DRAG_ACTION_NONE;
    call_python(cb, [&] {
        nb::handle app_obj = nb::find(cb->app);
        nb::object app_ref = nb::borrow(app_obj);
        nb::dict d;
        d["type"] = ev->type;
        d["x"] = ev->position.x;
        d["y"] = ev->position.y;
        d["formats"] = ev->formats;
        d["actions"] = ev->actions;
        d["modifiers"] = ev->modifiers;
        d["from_keyboard"] = ev->from_keyboard;
        d["from_self"] = ev->from_self;
        if (ev->source != nullptr) {
            d["source"] = Widget(app_ref, cb->app, ev->source);
        } else {
            d["source"] = nb::none();
        }
        if (ev->type == VX_EVENT_DROP) {
            d["text"] = ev->text != nullptr ? nb::object(nb::str(ev->text)) : nb::none();
            nb::list files;
            for (uint32_t i = 0; i < ev->file_count; ++i) {
                files.append(nb::str(ev->files[i]));
            }
            d["files"] = files;
        }
        nb::object r = cb->fn(Widget(app_ref, cb->app, target), d);
        answer = r.is_none() ? static_cast<uint32_t>(VX_DRAG_ACTION_NONE) : nb::cast<uint32_t>(r);
    });
    return answer;
}

void ui_dialog_trampoline(const vx_dialog_result *r, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    call_python(cb, [&] {
        nb::dict d;
        d["status"] = r->status;
        nb::list paths;
        for (uint32_t i = 0; i < r->path_count; ++i) {
            paths.append(nb::str(r->paths[i]));
        }
        d["paths"] = paths;
        d["filter_index"] = r->filter_index;
        d["button"] = r->button;
        d["backend"] = std::string(r->backend != nullptr ? r->backend : "");
        cb->fn(d);
    });
}


template <typename T> PyType_Slot *gc_slots() {
    static PyType_Slot slots[] = {
        {Py_tp_traverse, reinterpret_cast<void *>(+[](PyObject *self, visitproc visit, void *arg) -> int {
             Py_VISIT(Py_TYPE(self));
             if (!nb::inst_ready(self)) {
                 return 0;
             }
             return nb::inst_ptr<T>(self)->traverse(visit, arg);
         })},
        {Py_tp_clear, reinterpret_cast<void *>(+[](PyObject *self) -> int {
             if (nb::inst_ready(self)) {
                 nb::inst_ptr<T>(self)->clear();
             }
             return 0;
         })},
        {0, nullptr}};
    return slots;
}

#include "phase6_bindings.inc"

} // namespace

namespace vexel_py {
void check_result(vx_result r, const char *what) { check(r, what); }
void register_core(nb::module_ &m);
} // namespace vexel_py

NB_MODULE(_vexel, m) {
    m.doc() = "VexelUI native module: Framework mode (Layer 2) widgets, windows and the app loop.";
    m.def("api_version", &vx_api_version, "Runtime C ABI version (packed major.minor.patch).");
    m.def("api_version_string", &vx_api_version_string, "Runtime C ABI version as text.");
    nb::module_ core = m.def_submodule("core", "Library mode (Layer 1).");
    vexel_py::register_core(core);

    // ---- constants ----
    auto kind = m.def_submodule("Kind", "Widget kinds (enum vx_widget_kind).");
    const std::pair<const char *, uint32_t> kinds[] = {
        {"COLUMN", VX_WIDGET_COLUMN},           {"ROW", VX_WIDGET_ROW},
        {"BUTTON", VX_WIDGET_BUTTON},           {"LABEL", VX_WIDGET_LABEL},
        {"TEXT_INPUT", VX_WIDGET_TEXT_INPUT},   {"CHECKBOX", VX_WIDGET_CHECKBOX},
        {"TOGGLE", VX_WIDGET_TOGGLE},           {"SLIDER", VX_WIDGET_SLIDER},
        {"SCROLL_VIEW", VX_WIDGET_SCROLL_VIEW}, {"LIST_VIEW", VX_WIDGET_LIST_VIEW},
        {"DROPDOWN", VX_WIDGET_DROPDOWN},       {"MODAL", VX_WIDGET_MODAL},
        {"CONTEXT_MENU", VX_WIDGET_CONTEXT_MENU}, {"RADIO_GROUP", VX_WIDGET_RADIO_GROUP},
        {"TAB_VIEW", VX_WIDGET_TAB_VIEW},       {"PROGRESS_BAR", VX_WIDGET_PROGRESS_BAR},
        {"TOOLTIP", VX_WIDGET_TOOLTIP},         {"TREE_VIEW", VX_WIDGET_TREE_VIEW},
        {"MENU_BAR", VX_WIDGET_MENU_BAR},       {"MENU", VX_WIDGET_MENU},
        {"SPIN_BOX", VX_WIDGET_SPIN_BOX},       {"NUMBER_INPUT", VX_WIDGET_NUMBER_INPUT},
        {"TEXT_AREA", VX_WIDGET_TEXT_AREA},     {"SPLITTER", VX_WIDGET_SPLITTER},
        {"IMAGE", VX_WIDGET_IMAGE},             {"TABLE", VX_WIDGET_TABLE},
        {"DATE_PICKER", VX_WIDGET_DATE_PICKER}, {"COLOR_PICKER", VX_WIDGET_COLOR_PICKER},
    };
    for (const auto &k : kinds) {
        kind.attr(k.first) = k.second;
    }

    auto sig = m.def_submodule("Signal", "Widget notifications (enum vx_widget_signal).");
    sig.attr("ACTIVATE") = static_cast<uint32_t>(VX_WIDGET_ON_ACTIVATE);
    sig.attr("CHANGE") = static_cast<uint32_t>(VX_WIDGET_ON_CHANGE);
    sig.attr("SUBMIT") = static_cast<uint32_t>(VX_WIDGET_ON_SUBMIT);
    sig.attr("CLOSE") = static_cast<uint32_t>(VX_WIDGET_ON_CLOSE);
    sig.attr("FOCUS") = static_cast<uint32_t>(VX_WIDGET_ON_FOCUS);
    sig.attr("DOCK") = static_cast<uint32_t>(VX_WIDGET_ON_DOCK);

    auto mod = m.def_submodule("Mod", "Modifier flags (enum vx_modifier_flags).");
    mod.attr("SHIFT") = static_cast<uint32_t>(VX_MOD_SHIFT);
    mod.attr("CTRL") = static_cast<uint32_t>(VX_MOD_CTRL);
    mod.attr("ALT") = static_cast<uint32_t>(VX_MOD_ALT);
    mod.attr("SUPER") = static_cast<uint32_t>(VX_MOD_SUPER);

    auto key = m.def_submodule("Key", "Physical keys (enum vx_key).");
    for (uint32_t i = 0; i < 26; ++i) {
        const char name[2] = {static_cast<char>('A' + i), '\0'};
        key.attr(name) = static_cast<uint32_t>(VX_KEY_A + i);
    }
    for (uint32_t i = 1; i <= 9; ++i) {
        const std::string name = "D" + std::to_string(i);
        key.attr(name.c_str()) = static_cast<uint32_t>(VX_KEY_1 + i - 1);
    }
    key.attr("D0") = static_cast<uint32_t>(VX_KEY_0);
    for (uint32_t i = 1; i <= 12; ++i) {
        const std::string name = "F" + std::to_string(i);
        key.attr(name.c_str()) = static_cast<uint32_t>(VX_KEY_F1 + i - 1);
    }
    const std::pair<const char *, uint32_t> keys[] = {
        {"ENTER", VX_KEY_ENTER},         {"ESCAPE", VX_KEY_ESCAPE},       {"BACKSPACE", VX_KEY_BACKSPACE},
        {"TAB", VX_KEY_TAB},             {"SPACE", VX_KEY_SPACE},         {"INSERT", VX_KEY_INSERT},
        {"DELETE", VX_KEY_DELETE},       {"HOME", VX_KEY_HOME},           {"END", VX_KEY_END},
        {"PAGE_UP", VX_KEY_PAGE_UP},     {"PAGE_DOWN", VX_KEY_PAGE_DOWN}, {"LEFT", VX_KEY_LEFT},
        {"RIGHT", VX_KEY_RIGHT},         {"UP", VX_KEY_UP},               {"DOWN", VX_KEY_DOWN},
        {"LEFT_ALT", VX_KEY_LEFT_ALT},   {"KP_ENTER", VX_KEY_KP_ENTER},   {"KP_MULTIPLY", VX_KEY_KP_MULTIPLY},
        {"MINUS", VX_KEY_MINUS},         {"EQUAL", VX_KEY_EQUAL},         {"COMMA", VX_KEY_COMMA},
        {"PERIOD", VX_KEY_PERIOD},       {"SLASH", VX_KEY_SLASH},
    };
    for (const auto &k : keys) {
        key.attr(k.first) = k.second;
    }

    auto menu_flag = m.def_submodule("MenuItem", "Menu item flags (enum vx_menu_item_flags).");
    menu_flag.attr("DISABLED") = static_cast<uint32_t>(VX_MENU_ITEM_DISABLED);
    menu_flag.attr("CHECKABLE") = static_cast<uint32_t>(VX_MENU_ITEM_CHECKABLE);
    menu_flag.attr("CHECKED") = static_cast<uint32_t>(VX_MENU_ITEM_CHECKED);

    auto fit = m.def_submodule("ImageFit", "How an image fills its widget (enum vx_image_fit).");
    fit.attr("CONTAIN") = static_cast<uint32_t>(VX_IMAGE_FIT_CONTAIN);
    fit.attr("COVER") = static_cast<uint32_t>(VX_IMAGE_FIT_COVER);
    fit.attr("STRETCH") = static_cast<uint32_t>(VX_IMAGE_FIT_STRETCH);
    fit.attr("NONE") = static_cast<uint32_t>(VX_IMAGE_FIT_NONE);

    auto chrome = m.def_submodule("Chrome", "Window chrome presets (enum vx_chrome_preset).");
    chrome.attr("NATIVE") = static_cast<uint32_t>(VX_CHROME_NATIVE);
    chrome.attr("MACOS") = static_cast<uint32_t>(VX_CHROME_MACOS);
    chrome.attr("WIN11") = static_cast<uint32_t>(VX_CHROME_WIN11);
    chrome.attr("LINUX") = static_cast<uint32_t>(VX_CHROME_LINUX);
    chrome.attr("APP_DEFAULT") = static_cast<uint32_t>(VX_CHROME_APP_DEFAULT);

    auto role = m.def_submodule("Role", "Accessibility roles (enum vx_a11y_role).");
    const std::pair<const char *, uint32_t> roles[] = {
        {"WINDOW", VX_A11Y_ROLE_WINDOW},       {"GROUP", VX_A11Y_ROLE_GROUP},
        {"BUTTON", VX_A11Y_ROLE_BUTTON},       {"LABEL", VX_A11Y_ROLE_LABEL},
        {"TEXT_INPUT", VX_A11Y_ROLE_TEXT_INPUT}, {"CHECKBOX", VX_A11Y_ROLE_CHECKBOX},
        {"SLIDER", VX_A11Y_ROLE_SLIDER},       {"LIST", VX_A11Y_ROLE_LIST},
        {"LIST_ITEM", VX_A11Y_ROLE_LIST_ITEM}, {"MENU", VX_A11Y_ROLE_MENU},
        {"MENU_ITEM", VX_A11Y_ROLE_MENU_ITEM}, {"DIALOG", VX_A11Y_ROLE_DIALOG},
        {"COMBO_BOX", VX_A11Y_ROLE_COMBO_BOX}, {"MULTILINE_TEXT_INPUT", VX_A11Y_ROLE_MULTILINE_TEXT_INPUT},
        {"TAB_LIST", VX_A11Y_ROLE_TAB_LIST},   {"TAB", VX_A11Y_ROLE_TAB},
        {"TAB_PANEL", VX_A11Y_ROLE_TAB_PANEL}, {"PROGRESS_BAR", VX_A11Y_ROLE_PROGRESS_BAR},
        {"TOOLTIP", VX_A11Y_ROLE_TOOLTIP},     {"TREE", VX_A11Y_ROLE_TREE},
        {"TREE_ITEM", VX_A11Y_ROLE_TREE_ITEM}, {"MENU_BAR", VX_A11Y_ROLE_MENU_BAR},
        {"SPIN_BUTTON", VX_A11Y_ROLE_SPIN_BUTTON}, {"SPLITTER", VX_A11Y_ROLE_SPLITTER},
        {"IMAGE", VX_A11Y_ROLE_IMAGE},         {"TABLE", VX_A11Y_ROLE_TABLE},
        {"ROW", VX_A11Y_ROLE_ROW},             {"CELL", VX_A11Y_ROLE_CELL},
        {"COLUMN_HEADER", VX_A11Y_ROLE_COLUMN_HEADER}, {"GRID", VX_A11Y_ROLE_GRID},
        {"GRID_CELL", VX_A11Y_ROLE_GRID_CELL},
    };
    for (const auto &r : roles) {
        role.attr(r.first) = r.second;
    }
    auto st = m.def_submodule("State", "Accessibility state flags.");
    st.attr("FOCUSABLE") = static_cast<uint32_t>(VX_A11Y_STATE_FOCUSABLE);
    st.attr("DISABLED") = static_cast<uint32_t>(VX_A11Y_STATE_DISABLED);
    st.attr("CHECKED") = static_cast<uint32_t>(VX_A11Y_STATE_CHECKED);
    st.attr("EXPANDED") = static_cast<uint32_t>(VX_A11Y_STATE_EXPANDED);
    st.attr("HIDDEN") = static_cast<uint32_t>(VX_A11Y_STATE_HIDDEN);
    st.attr("SELECTED") = static_cast<uint32_t>(VX_A11Y_STATE_SELECTED);
    st.attr("MODAL") = static_cast<uint32_t>(VX_A11Y_STATE_MODAL);
    st.attr("EXPANDABLE") = static_cast<uint32_t>(VX_A11Y_STATE_EXPANDABLE);
    auto act = m.def_submodule("Action", "Accessibility actions.");
    act.attr("CLICK") = static_cast<uint32_t>(VX_A11Y_ACTION_CLICK);
    act.attr("FOCUS") = static_cast<uint32_t>(VX_A11Y_ACTION_FOCUS);
    act.attr("INCREMENT") = static_cast<uint32_t>(VX_A11Y_ACTION_INCREMENT);
    act.attr("DECREMENT") = static_cast<uint32_t>(VX_A11Y_ACTION_DECREMENT);
    act.attr("SET_VALUE") = static_cast<uint32_t>(VX_A11Y_ACTION_SET_VALUE);
    act.attr("EXPAND") = static_cast<uint32_t>(VX_A11Y_ACTION_EXPAND);
    act.attr("COLLAPSE") = static_cast<uint32_t>(VX_A11Y_ACTION_COLLAPSE);

    // ---- App ----
    nb::class_<App> app_cls(m, "App", "The application: owns windows and runs the loop (vx_app).",
                            nb::type_slots(gc_slots<App>()));
    app_cls
        .def("__init__",
             [](App *self, const std::string &name, uint32_t chrome_preset, const std::string &theme) {
                 new (self) App(name, chrome_preset, theme);
             },
             nb::arg("name") = "VexelUI", nb::arg("chrome") = static_cast<uint32_t>(VX_CHROME_NATIVE),
             nb::arg("theme") = "")
        .def("run", &App::run, "Run the loop until quit() or the last window closes (GIL released).")
        .def("quit", &App::quit, nb::arg("exit_code") = 0)
        .def("destroy", &App::destroy, "Destroy every window and widget now.")
        .def("set_theme", [](App &a, const std::string &t) { check(vx_app_set_theme(a.get(), t.c_str()), "set_theme"); })
        .def_prop_ro("theme", [](App &a) { return std::string(vx_app_get_theme(a.get())); })
        .def("set_dark", [](App &a, bool dark) {
            check(vx_app_set_color_scheme(a.get(), dark ? VX_COLOR_SCHEME_DARK : VX_COLOR_SCHEME_LIGHT), "set_color_scheme");
        })
        .def("set_font_family", [](App &a, const std::string &f) {
            check(vx_app_set_font_family(a.get(), f.c_str()), "set_font_family");
        })
        .def("add_timer",
             [](App &a, uint32_t delay_ms, uint32_t interval_ms, nb::object fn) {
                 Callback *cb = a.keep(std::move(fn));
                 uint32_t id = 0;
                 check(vx_app_add_timer(a.get(), delay_ms, interval_ms, task_trampoline, cb, &id), "add_timer");
                 return id;
             },
             nb::arg("delay_ms"), nb::arg("interval_ms"), nb::arg("callback"),
             "Call `callback()` after delay_ms, then every interval_ms if non-zero.")
        .def("remove_timer", [](App &a, uint32_t id) { check(vx_app_remove_timer(a.get(), id), "remove_timer"); })
        // ---- Phase 5 ----
        .def_prop_ro("windows", [](nb::object self) {
            App &a = nb::cast<App &>(self);
            std::vector<Window> out;
            for (size_t i = 0; i < vx_app_window_count(a.get()); ++i) {
                out.emplace_back(self, &a, vx_app_window_at(a.get(), i));
            }
            return out;
        }, "Open windows (pop-outs and built-in dialogs included).")
        .def("set_quit_on_last_window_closed", [](App &a, bool quit) {
            check(vx_app_set_quit_on_last_window_closed(a.get(), quit), "set_quit_on_last_window_closed");
        })
        .def_prop_ro("drag_active", [](App &a) { return vx_app_drag_active(a.get()); })
        .def("file_dialog",
             [](nb::object self, nb::object callback, uint32_t dialog_kind, std::optional<Window *> parent,
                std::optional<std::string> title, std::optional<std::string> folder,
                std::optional<std::string> file_name,
                std::optional<std::vector<std::pair<std::string, std::string>>> filters, uint32_t filter_index,
                bool multiple) {
                 App &a = nb::cast<App &>(self);
                 std::vector<vx_file_filter> f;
                 if (filters) {
                     for (const auto &p : *filters) {
                         f.push_back(vx_file_filter{p.first.c_str(), p.second.c_str()});
                     }
                 }
                 vx_file_dialog_desc d{};
                 d.struct_size = sizeof(d);
                 d.kind = dialog_kind;
                 d.flags = multiple ? static_cast<uint32_t>(VX_FILE_DIALOG_MULTIPLE) : 0U;
                 d.title = title ? title->c_str() : nullptr;
                 d.folder = folder ? folder->c_str() : nullptr;
                 d.file_name = file_name ? file_name->c_str() : nullptr;
                 d.filters = f.empty() ? nullptr : f.data();
                 d.filter_count = static_cast<uint32_t>(f.size());
                 d.filter_index = filter_index;
                 Callback *cb = a.keep(std::move(callback));
                 vx_ui_window *pw = parent && *parent != nullptr ? (*parent)->get() : nullptr;
                 vx_result r = VX_OK;
                 {
                     nb::gil_scoped_release release; // a built-in dialog lays out its window
                     r = vx_ui_file_dialog(a.get(), pw, &d, ui_dialog_trampoline, cb);
                 }
                 a.raise_pending();
                 check(r, "vx_ui_file_dialog");
             },
             nb::arg("callback"), nb::arg("kind") = 0U, nb::arg("parent") = nb::none(), nb::arg("title") = nb::none(),
             nb::arg("folder") = nb::none(), nb::arg("file_name") = nb::none(), nb::arg("filters") = nb::none(),
             nb::arg("filter_index") = 0U, nb::arg("multiple") = false,
             "Native file dialog, or VexelUI's own where the desktop has none; callback(result: dict).")
        .def("message_box",
             [](nb::object self, nb::object callback, const std::string &message, std::optional<Window *> parent,
                std::optional<std::string> title, std::optional<std::string> detail, uint32_t icon, uint32_t buttons,
                uint32_t default_button) {
                 App &a = nb::cast<App &>(self);
                 vx_message_box_desc d{};
                 d.struct_size = sizeof(d);
                 d.title = title ? title->c_str() : nullptr;
                 d.message = message.c_str();
                 d.detail = detail ? detail->c_str() : nullptr;
                 d.icon = icon;
                 d.buttons = buttons;
                 d.default_button = default_button;
                 Callback *cb = a.keep(std::move(callback));
                 vx_ui_window *pw = parent && *parent != nullptr ? (*parent)->get() : nullptr;
                 vx_result r = VX_OK;
                 {
                     nb::gil_scoped_release release;
                     r = vx_ui_message_box(a.get(), pw, &d, ui_dialog_trampoline, cb);
                 }
                 a.raise_pending();
                 check(r, "vx_ui_message_box");
             },
             nb::arg("callback"), nb::arg("message"), nb::arg("parent") = nb::none(), nb::arg("title") = nb::none(),
             nb::arg("detail") = nb::none(), nb::arg("icon") = 0U, nb::arg("buttons") = 0U,
             nb::arg("default_button") = 0U, "Native message box, or VexelUI's own; callback(result: dict).")
        .def("__enter__", [](nb::object self) { return self; })
        .def("__exit__", [](App &a, nb::args) { a.destroy(); });

    // ---- Window ----
    nb::class_<Window> win_cls(m, "Window", "A framework window (vx_ui_window) with a root column widget.",
                               nb::type_slots(gc_slots<Window>()));
    win_cls
        .def("__init__",
             [](Window *self, nb::object app, const std::string &title, int32_t width, int32_t height,
                uint32_t chrome_preset, bool hidden) { new (self) Window(app, title, width, height, chrome_preset, hidden); },
             nb::arg("app"), nb::arg("title") = "", nb::arg("width") = 800, nb::arg("height") = 600,
             nb::arg("chrome") = static_cast<uint32_t>(VX_CHROME_APP_DEFAULT), nb::arg("hidden") = false)
        .def_prop_ro("root", &Window::root)
        .def("show", &Window::show)
        .def("destroy", &Window::destroy)
        .def("update", &Window::update, "Lay out and paint pending damage now (GIL released).")
        .def_prop_rw("chrome", &Window::chrome, &Window::set_chrome)
        .def_prop_ro("theme", &Window::theme)
        .def("set_title", &Window::set_title)
        .def_prop_ro("focus", &Window::focus)
        .def("focus_next", &Window::focus_next, nb::arg("backward") = false)
        .def("add_shortcut", &Window::add_shortcut, nb::arg("key"), nb::arg("mods"), nb::arg("callback"))
        .def("remove_shortcut", &Window::remove_shortcut)
        .def("key", &Window::key, nb::arg("keycode"), nb::arg("mods") = 0,
             "Press and release a key as the OS would send it; returns True if consumed.")
        .def("key_event", &Window::key_event, nb::arg("keycode"), nb::arg("pressed"), nb::arg("mods") = 0)
        .def("type_text", &Window::type_text)
        .def("mouse_move", &Window::mouse_move)
        .def("click", &Window::click, nb::arg("x"), nb::arg("y"), nb::arg("button") = static_cast<uint32_t>(VX_MOUSE_LEFT),
             nb::arg("clicks") = 1)
        .def("a11y_focus", &Window::a11y_focus, "The node a screen reader sees focused, as a dict.")
        .def("a11y_nodes", &Window::a11y_nodes, "Every accessibility node, depth first, as dicts.")
        .def("a11y_action", &Window::a11y_action, nb::arg("node_id"), nb::arg("action"), nb::arg("value") = nb::none(),
             "Send an action as assistive technology would.")
        .def("frame_stats", &Window::frame_stats)
        // ---- Phase 5 ----
        .def("__eq__", [](const Window &a, nb::handle b) {
            return nb::isinstance<Window>(b) && a.id() == nb::cast<const Window &>(b).id();
        })
        .def("__hash__", [](const Window &a) { return static_cast<Py_hash_t>(a.id()); })
        .def_prop_rw("owner",
                     [](const Window &w) { return wrap_window(w.app_obj(), w.app(), vx_ui_window_get_owner(w.get())); },
                     [](Window &w, std::optional<Window *> o) {
                         check(vx_ui_window_set_owner(w.get(), o && *o != nullptr ? (*o)->get() : nullptr), "set_owner");
                     }, nb::arg("owner").none())
        .def_prop_ro("drop_highlight", [](const Window &w) {
            vx_widget *h = vx_ui_window_drop_highlight(w.get());
            return h != nullptr ? std::optional<Widget>(Widget(w.app_obj(), w.app(), h)) : std::nullopt;
        }, "The drop target outlined right now, or None.")
        .def("simulate_drop",
             [](Window &w, uint32_t type, float x, float y, std::optional<std::string> text,
                std::optional<std::vector<std::string>> files, uint32_t actions) {
                 std::vector<std::string> fs = files.value_or(std::vector<std::string>());
                 std::vector<const char *> ptrs;
                 for (const std::string &f : fs) {
                     ptrs.push_back(f.c_str());
                 }
                 vx_drag_data d{};
                 d.struct_size = sizeof(d);
                 d.text = text ? text->c_str() : nullptr;
                 d.text_length = text ? text->size() : 0;
                 d.files = ptrs.empty() ? nullptr : ptrs.data();
                 d.file_count = static_cast<uint32_t>(ptrs.size());
                 const bool has = text.has_value() || files.has_value();
                 check(vx_window_simulate_drop(vx_ui_window_native(w.get()), type, vx_point{x, y}, has ? &d : nullptr,
                                               actions),
                       "vx_window_simulate_drop");
                 {
                     nb::gil_scoped_release release;
                     vx_poll_events(); // dispatch the queued drag event
                 }
                 w.update();
             },
             nb::arg("type"), nb::arg("x"), nb::arg("y"), nb::arg("text") = nb::none(), nb::arg("files") = nb::none(),
             nb::arg("actions") = 0U, "Tests: deliver an OS drag event (vexel.core.Event.DRAG_ENTER ... DROP).")
        .def_prop_ro("is_open", &Window::is_open)
        .def("close", [](Window &w) {
            vx_event e = make_event(VX_EVENT_CLOSE_REQUESTED);
            w.dispatch(e);
            w.app()->raise_pending();
        }, "Close as the close button would (pop-outs dock, dialogs cancel).");

    // ---- Widget ----
    nb::class_<Widget> widget_cls(m, "Widget", "A widget in a window's tree (vx_widget).",
                                  nb::type_slots(gc_slots<Widget>()));
    widget_cls
        .def("__eq__", [](const Widget &a, nb::handle b) {
            return nb::isinstance<Widget>(b) && a.id() == nb::cast<const Widget &>(b).id();
        })
        .def("__hash__", [](const Widget &a) { return static_cast<Py_hash_t>(a.id()); })
        .def("__repr__", [](const Widget &w) {
            if (!w.alive()) {
                return std::string("<vexel.Widget (destroyed)>");
            }
            return "<vexel.Widget kind=" + std::to_string(vx_widget_get_kind(w.get())) + ">";
        })
        .def_prop_ro("alive", &Widget::alive)
        .def("add", &add_child, nb::arg("kind"), nb::arg("text") = nb::none(), "Create a child widget.")
        .def("destroy", &Widget::destroy)
        .def_prop_ro("kind", [](Widget &w) { return vx_widget_get_kind(w.get()); })
        .def_prop_ro("parent", [](Widget &w) { return w.wrap_or_none(vx_widget_parent(w.get())); })
        .def_prop_ro("children", [](Widget &w) {
            std::vector<Widget> out;
            vx_widget *p = w.get();
            for (size_t i = 0; i < vx_widget_child_count(p); ++i) {
                out.push_back(w.wrap(vx_widget_child_at(p, i)));
            }
            return out;
        })
        .def_prop_rw("text",
                     [](Widget &w) {
                         vx_widget *p = w.get();
                         return read_text([&](char *b, size_t s) { return vx_widget_get_text(p, b, s); });
                     },
                     [](Widget &w, const std::string &t) {
                         check(vx_widget_set_text(w.get(), t.c_str()), "set_text");
                         w.app()->raise_pending();
                     })
        .def_prop_rw("value", [](Widget &w) { return vx_widget_get_value(w.get()); },
                     [](Widget &w, double v) {
                         check(vx_widget_set_value(w.get(), v), "set_value");
                         w.app()->raise_pending();
                     })
        .def_prop_rw("enabled", [](Widget &w) { return vx_widget_is_enabled(w.get()); },
                     [](Widget &w, bool e) { check(vx_widget_set_enabled(w.get(), e), "set_enabled"); })
        .def_prop_rw("visible", [](Widget &w) { return vx_widget_is_visible(w.get()); },
                     [](Widget &w, bool v) { check(vx_widget_set_visible(w.get(), v), "set_visible"); })
        .def("set_placeholder", [](Widget &w, const std::string &t) {
            check(vx_widget_set_placeholder(w.get(), t.c_str()), "set_placeholder");
        })
        .def("set_accessible_label", [](Widget &w, std::optional<std::string> t) {
            check(vx_widget_set_accessible_label(w.get(), t ? t->c_str() : nullptr), "set_accessible_label");
        })
        .def("set_tooltip", [](Widget &w, std::optional<std::string> t) {
            vx_widget *p = w.get();
            if (!t || t->empty()) {
                for (size_t i = 0; i < vx_widget_child_count(p); ++i) {
                    vx_widget *c = vx_widget_child_at(p, i);
                    if (vx_widget_get_kind(c) == VX_WIDGET_TOOLTIP) {
                        w.app()->forget_tree(c);
                    }
                }
            }
            check(vx_widget_set_tooltip(p, t ? t->c_str() : nullptr), "set_tooltip");
        })
        .def("set_range", [](Widget &w, double mn, double mx, double step) {
            check(vx_widget_set_range(w.get(), mn, mx, step), "set_range");
        }, nb::arg("min"), nb::arg("max"), nb::arg("step") = 0.0)
        .def("set_size", [](Widget &w, float width, float height) {
            check(vx_widget_set_size(w.get(), width, height), "set_size");
        }, nb::arg("width"), nb::arg("height") = 0.0f)
        .def_prop_ro("frame", [](Widget &w) {
            vx_rect f{};
            check(vx_widget_get_frame(w.get(), &f), "get_frame");
            return std::make_tuple(f.x, f.y, f.width, f.height);
        })
        .def("add_item", [](Widget &w, const std::string &t) { check(vx_widget_add_item(w.get(), t.c_str()), "add_item"); })
        .def("clear_items", [](Widget &w) { check(vx_widget_clear_items(w.get()), "clear_items"); })
        .def_prop_ro("item_count", [](Widget &w) { return vx_widget_item_count(w.get()); })
        .def("focus", [](Widget &w) {
            check(vx_widget_focus(w.get()), "focus");
            w.app()->raise_pending();
        })
        .def_prop_ro("has_focus", [](Widget &w) { return vx_widget_has_focus(w.get()); })
        .def("open", [](Widget &w, std::optional<std::pair<float, float>> at) {
            vx_point p{0.0f, 0.0f};
            if (at) {
                p = vx_point{at->first, at->second};
            }
            check(vx_widget_open(w.get(), at ? &p : nullptr), "open");
        }, nb::arg("at") = nb::none())
        .def("close", [](Widget &w) { check(vx_widget_close(w.get()), "close"); })
        .def_prop_ro("is_open", [](Widget &w) { return vx_widget_is_open(w.get()); })
        .def("set_context_menu", [](Widget &w, std::optional<Widget> menu) {
            check(vx_widget_set_context_menu(w.get(), menu ? menu->get() : nullptr), "set_context_menu");
        })
        .def("scroll_into_view", [](Widget &w) { check(vx_widget_scroll_into_view(w.get()), "scroll_into_view"); })
        .def("connect", &connect, nb::arg("signal"), nb::arg("callback"),
             "Call `callback(widget)` on the signal; returns a connection id.")
        .def("disconnect", [](Widget &w, uint32_t id) { check(vx_widget_disconnect(w.get(), id), "disconnect"); })
        .def("on_activate", [](Widget &w, nb::object fn) { connect(w, VX_WIDGET_ON_ACTIVATE, std::move(fn)); return w; })
        .def("on_change", [](Widget &w, nb::object fn) { connect(w, VX_WIDGET_ON_CHANGE, std::move(fn)); return w; })
        .def("on_submit", [](Widget &w, nb::object fn) { connect(w, VX_WIDGET_ON_SUBMIT, std::move(fn)); return w; })
        .def("on_close", [](Widget &w, nb::object fn) { connect(w, VX_WIDGET_ON_CLOSE, std::move(fn)); return w; })
        // ---- Phase 5: windows, pop-outs, drag and drop ----
        .def("on_dock", [](Widget &w, nb::object fn) { connect(w, VX_WIDGET_ON_DOCK, std::move(fn)); return w; })
        .def_prop_ro("window", [](Widget &w) { return wrap_window(w.app_obj(), w.app(), vx_widget_window(w.get())); })
        .def("reparent", [](Widget &w, Widget &parent, int64_t index) {
            vx_widget *c = w.get();
            vx_widget *p = parent.get();
            vx_result r = VX_OK;
            {
                nb::gil_scoped_release release;
                r = vx_widget_reparent(c, p, index < 0 ? SIZE_MAX : static_cast<size_t>(index));
            }
            w.app()->raise_pending();
            check(r, "vx_widget_reparent");
        }, nb::arg("new_parent"), nb::arg("index") = -1, "Move this subtree under new_parent (any window of the app).")
        .def("pop_out", [](Widget &w, std::optional<std::string> title, int32_t width, int32_t height) {
            vx_widget *c = w.get();
            vx_ui_window_desc d{};
            d.struct_size = sizeof(d);
            d.title = title ? title->c_str() : nullptr;
            d.width = width;
            d.height = height;
            d.chrome = VX_CHROME_APP_DEFAULT;
            d.flags = VX_WINDOW_RESIZABLE;
            const bool custom = title.has_value() && width > 0 && height > 0;
            vx_ui_window *out = nullptr;
            vx_result r = VX_OK;
            {
                nb::gil_scoped_release release; // creates and lays out a window
                r = vx_widget_pop_out(c, custom ? &d : nullptr, &out);
            }
            w.app()->raise_pending();
            check(r, "vx_widget_pop_out");
            return Window(w.app_obj(), w.app(), out);
        }, nb::arg("title") = nb::none(), nb::arg("width") = 0, nb::arg("height") = 0,
           "Move this widget into its own window (owned by its window); returns it.")
        .def("dock", [](Widget &w) {
            vx_widget *c = w.get();
            vx_result r = VX_OK;
            {
                nb::gil_scoped_release release;
                r = vx_widget_dock(c);
            }
            w.app()->raise_pending();
            check(r, "vx_widget_dock");
        }, "Put a popped-out widget back where it was.")
        .def_prop_ro("popout_window", [](Widget &w) {
            return wrap_window(w.app_obj(), w.app(), vx_widget_popout_window(w.get()));
        })
        .def("set_drag_source", [](Widget &w, nb::object provide, nb::object finished) {
            if (provide.is_none()) {
                check(vx_widget_set_drag_source(w.get(), nullptr), "vx_widget_set_drag_source");
                return;
            }
            if (!PyCallable_Check(provide.ptr()) || (!finished.is_none() && !PyCallable_Check(finished.ptr()))) {
                throw nb::type_error("set_drag_source: provide and finished must be callable");
            }
            Callback *cb = w.app()->keep(std::move(provide));
            cb->fn2 = std::move(finished);
            vx_drag_source_desc d{};
            d.struct_size = sizeof(d);
            d.provide = drag_provide_trampoline;
            d.finished = drag_finished_trampoline;
            d.userdata = cb;
            check(vx_widget_set_drag_source(w.get(), &d), "vx_widget_set_drag_source");
        }, nb::arg("provide").none(), nb::arg("finished") = nb::none(),
           "provide(widget) -> None or (text, files, actions); finished(widget, action).")
        .def("set_drop_target", [](Widget &w, uint32_t formats, nb::object fn) {
            if (formats == 0U || fn.is_none()) {
                check(vx_widget_set_drop_target(w.get(), 0U, nullptr, nullptr), "vx_widget_set_drop_target");
                return;
            }
            if (!PyCallable_Check(fn.ptr())) {
                throw nb::type_error("set_drop_target: callback must be callable");
            }
            Callback *cb = w.app()->keep(std::move(fn));
            check(vx_widget_set_drop_target(w.get(), formats, drop_trampoline, cb), "vx_widget_set_drop_target");
        }, nb::arg("formats"), nb::arg("callback").none(),
           "callback(widget, event: dict) -> action (vexel.core.DragAction) for ENTER/OVER/DROP.")
        .def("start_keyboard_drag", [](Widget &w) {
            vx_widget *c = w.get();
            vx_result r = VX_OK;
            {
                nb::gil_scoped_release release;
                r = vx_widget_start_keyboard_drag(c);
            }
            w.app()->raise_pending();
            check(r, "vx_widget_start_keyboard_drag");
        }, "What Ctrl+Shift+D does on the focused drag source.")
        .def("a11y", [](Widget &w) { return a11y_info(vx_widget_a11y_node(w.get())); },
             "This widget's accessibility node, as a dict.")
        // ListView
        .def("set_list_source", [](Widget &w, size_t count, nb::object fn) {
            Callback *cb = w.app()->keep(std::move(fn));
            check(vx_list_view_set_source(w.get(), count, list_trampoline, cb), "set_list_source");
        }, nb::arg("count"), nb::arg("text_fn"), "Rows come from `text_fn(index) -> str` (only rows on screen).")
        .def("list_scroll_to", [](Widget &w, size_t row) { check(vx_list_view_scroll_to(w.get(), row), "list_scroll_to"); })
        // TabView
        .def("add_page", [](Widget &w, const std::string &title) {
            vx_widget *page = nullptr;
            check(vx_tab_view_add_page(w.get(), title.c_str(), &page), "add_page");
            return w.wrap(page);
        })
        // TreeView
        .def("add_node", [](Widget &w, uint32_t parent, const std::string &t) {
            uint32_t id = 0;
            check(vx_tree_view_add_node(w.get(), parent, t.c_str(), &id), "add_node");
            return id;
        }, nb::arg("parent"), nb::arg("text"), "Add a tree node under `parent` (0: top level); returns its id.")
        .def("remove_node", [](Widget &w, uint32_t id) { check(vx_tree_view_remove_node(w.get(), id), "remove_node"); })
        .def("clear_nodes", [](Widget &w) { check(vx_tree_view_clear(w.get()), "clear_nodes"); })
        .def("set_node_text", [](Widget &w, uint32_t id, const std::string &t) {
            check(vx_tree_view_set_node_text(w.get(), id, t.c_str()), "set_node_text");
        })
        .def("node_text", [](Widget &w, uint32_t id) {
            vx_widget *p = w.get();
            return read_text([&](char *b, size_t s) { return vx_tree_view_get_node_text(p, id, b, s); });
        })
        .def("set_expanded", [](Widget &w, uint32_t id, bool e) {
            check(vx_tree_view_set_expanded(w.get(), id, e), "set_expanded");
        })
        .def("is_expanded", [](Widget &w, uint32_t id) { return vx_tree_view_is_expanded(w.get(), id); })
        .def_prop_ro("node_count", [](Widget &w) { return vx_tree_view_node_count(w.get()); })
        .def("scroll_to_node", [](Widget &w, uint32_t id) { check(vx_tree_view_scroll_to(w.get(), id), "scroll_to_node"); })
        // MenuBar and Menu
        .def("add_menu", [](Widget &w, const std::string &title) {
            vx_widget *menu = nullptr;
            check(vx_menu_bar_add_menu(w.get(), title.c_str(), &menu), "add_menu");
            return w.wrap(menu);
        })
        .def("add_menu_item", [](Widget &w, const std::string &t, uint32_t k, uint32_t mods, uint32_t flags) {
            uint32_t index = 0;
            check(vx_menu_add_item(w.get(), t.c_str(), k, mods, flags, &index), "add_menu_item");
            return index;
        }, nb::arg("text"), nb::arg("key") = 0, nb::arg("mods") = 0, nb::arg("flags") = 0)
        .def("add_separator", [](Widget &w) {
            uint32_t index = 0;
            check(vx_menu_add_separator(w.get(), &index), "add_separator");
            return index;
        })
        .def("set_item_enabled", [](Widget &w, uint32_t i, bool e) {
            check(vx_menu_set_item_enabled(w.get(), i, e), "set_item_enabled");
        })
        .def("set_item_checked", [](Widget &w, uint32_t i, bool c) {
            check(vx_menu_set_item_checked(w.get(), i, c), "set_item_checked");
        })
        .def("is_item_checked", [](Widget &w, uint32_t i) { return vx_menu_is_item_checked(w.get(), i); })
        // Splitter
        .def("set_vertical", [](Widget &w, bool v) { check(vx_splitter_set_vertical(w.get(), v), "set_vertical"); })
        // Image
        .def("set_pixels", [](Widget &w, nb::bytes data, int32_t width, int32_t height, int32_t stride, bool premul) {
            if (stride == 0) {
                stride = width * 4;
            }
            if (width < 0 || height < 0 || stride < width * 4 ||
                data.size() < static_cast<size_t>(stride) * static_cast<size_t>(height)) {
                throw nb::value_error("set_pixels: data is smaller than stride * height");
            }
            const void *px = data.c_str();
            vx_widget *p = w.get();
            check(vx_image_set_pixels(p, width, height, stride, px, premul), "set_pixels");
        }, nb::arg("data"), nb::arg("width"), nb::arg("height"), nb::arg("stride") = 0, nb::arg("premultiplied") = false,
           "RGBA8 pixels (straight alpha unless premultiplied).")
        .def("set_fit", [](Widget &w, uint32_t f) { check(vx_image_set_fit(w.get(), f), "set_fit"); })
        // Table
        .def("add_column", [](Widget &w, const std::string &t, float width) {
            check(vx_table_add_column(w.get(), t.c_str(), width), "add_column");
        }, nb::arg("title"), nb::arg("width") = 0.0f)
        .def_prop_ro("column_count", [](Widget &w) { return vx_table_column_count(w.get()); })
        .def("set_table_source", [](Widget &w, size_t rows, nb::object fn) {
            Callback *cb = w.app()->keep(std::move(fn));
            check(vx_table_set_source(w.get(), rows, table_trampoline, cb), "set_table_source");
        }, nb::arg("rows"), nb::arg("text_fn"), "Cells come from `text_fn(row, column) -> str` (only rows on screen).")
        .def("table_scroll_to", [](Widget &w, size_t row) { check(vx_table_scroll_to(w.get(), row), "table_scroll_to"); })
        .def_prop_ro("current_column", [](Widget &w) { return vx_table_current_column(w.get()); })
        // DatePicker
        .def_prop_rw("date",
                     [](Widget &w) {
                         int32_t y = 0;
                         uint32_t mo = 0;
                         uint32_t d = 0;
                         check(vx_date_picker_get_date(w.get(), &y, &mo, &d), "get_date");
                         return std::make_tuple(y, mo, d);
                     },
                     [](Widget &w, std::tuple<int32_t, uint32_t, uint32_t> v) {
                         check(vx_date_picker_set_date(w.get(), std::get<0>(v), std::get<1>(v), std::get<2>(v)),
                               "set_date");
                     })
        // ColorPicker
        .def_prop_rw("color",
                     [](Widget &w) {
                         vx_color c{};
                         check(vx_color_picker_get_color(w.get(), &c), "get_color");
                         return std::make_tuple(c.r, c.g, c.b);
                     },
                     [](Widget &w, std::tuple<float, float, float> v) {
                         check(vx_color_picker_set_color(w.get(), vx_color{std::get<0>(v), std::get<1>(v), std::get<2>(v), 1.0f}),
                               "set_color");
                     });

    // ---- Phase 6 ----
    register_phase6(m, app_cls, win_cls, widget_cls);
}
