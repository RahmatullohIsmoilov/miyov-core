// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// nanobind module `miyov._miyov`: Framework mode (Layer 2) for Python.
// Private: the public, typed API is the Python code in miyov/ (App, Window,
// one class per widget), which keeps one Python object per widget here
// (Widget.object).
//
// Built strictly on the public C11 headers (include/miyov/*.h).
//
// GIL rules: every call that lays out, paints, publishes accessibility or
// blocks on events (App.run, Window.update, the event-injection helpers)
// runs under nb::gil_scoped_release; C callbacks into Python (signals,
// timers, shortcuts, list and table cells) take the GIL back with
// nb::gil_scoped_acquire. An exception raised in a callback is kept and
// re-raised from the call that triggered it (App.run stops first).
//
// Callbacks: each belongs to a C object (a widget, a timer, a signal) and is
// freed with it, but only from the top of the loop (App::purge), never while
// C code may still be walking a list that names it.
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

#include <miyov/miyov.h>
#include <miyov/testing.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "layout_style.hpp"

namespace nb = nanobind;

namespace {

// ---- errors ----------------------------------------------------------------------------

const char *result_name(mv_result r) {
    switch (r) {
    case MV_ERROR_INVALID_ARGUMENT:
        return "invalid argument";
    case MV_ERROR_OUT_OF_MEMORY:
        return "out of memory";
    case MV_ERROR_NOT_FOUND:
        return "not found";
    case MV_ERROR_UNSUPPORTED:
        return "unsupported";
    case MV_ERROR_INVALID_STATE:
        return "invalid state";
    case MV_ERROR_CANCELLED:
        return "cancelled";
    case MV_ERROR_LIMIT_REACHED:
        return "limit reached";
    default:
        return "error";
    }
}

void check(mv_result r, const char *what) {
    if (r == MV_OK) {
        return;
    }
    const std::string msg = std::string(what) + ": " + result_name(r) + " (" + std::to_string(r) + ")";
    if (r == MV_ERROR_INVALID_ARGUMENT || r == MV_ERROR_UNSUPPORTED) {
        throw nb::value_error(msg.c_str());
    }
    if (r == MV_ERROR_NOT_FOUND) {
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

// The rows of a list or table given as Python lists: copied, so painting
// them never needs the GIL.
struct Cells {
    std::vector<std::vector<std::string>> rows;
};

// A Python callable the C side calls back. Owned by its App; `owner` is the
// C object that calls it and `slot` which of that object's callbacks it is.
struct Callback {
    App *app = nullptr;
    nb::object fn;
    nb::object fn2; // a second callable where a C API takes two (drag source: provide, finished)
    const void *owner = nullptr;
    uint64_t slot = 0;
    bool retired = false; // its C object is gone: never call it again
};

// Callback slots. Shortcuts, subscriptions and timers use their C ids; a
// widget's connections their ids plus SLOT_CONNECTION, apart from these:
enum : uint64_t { SLOT_SOURCE = 1, SLOT_DRAG = 2, SLOT_DROP = 3, SLOT_CONNECTION = 1ULL << 32U };
// Owner of the timers' callbacks; the slot is the timer id.
const char timer_owner = 0;

void purge_task(mv_app *, void *userdata);

class App {
  public:
    App(const std::string &name, uint32_t chrome, const std::string &theme) {
        mv_app_desc d{};
        d.struct_size = sizeof(d);
        d.name = name.c_str();
        d.chrome = chrome;
        d.theme = theme.empty() ? nullptr : theme.c_str();
        check(mv_app_create(&d, &app_), "mv_app_create");
    }
    ~App() { destroy(); }
    App(const App &) = delete;
    App &operator=(const App &) = delete;

    mv_app *get() const {
        if (app_ == nullptr) {
            throw std::runtime_error("the App was destroyed");
        }
        return app_;
    }
    bool alive() const { return app_ != nullptr; }

    // A signal or model that Python no longer needs. Its garbage collector
    // runs on any thread, but the C object belongs to the UI thread.
    template <void (*Destroy)(mv_app *, void *)> void free_native(void *native) {
        if (std::this_thread::get_id() == thread_) {
            Destroy(app_, native);
        } else if (mv_app_post(app_, Destroy, native) != MV_OK) {
            return; // no memory: it stays until the App goes
        }
        retire(native);
    }

    // Windows made with miyov.Window(...): they stay allocated, closed or
    // not, until Window.destroy() or the App goes. Every other window (a
    // pop-out, a built-in dialog) the App frees once it closes.
    std::unordered_set<const mv_ui_window *> user_windows;

    void destroy() {
        if (app_ != nullptr) {
            // Forget it first: a dialog dismissed by this must not find an
            // App that is half gone.
            mv_app_destroy(std::exchange(app_, nullptr));
        }
        user_windows.clear();
        // After the C objects that use them are gone. Moved out first:
        // freeing a Python object can run code that comes back here.
        auto live = std::move(live_);
        auto callbacks = std::move(callbacks_);
        auto retired = std::move(retired_);
        live_.clear();
        callbacks_.clear();
        retired_.clear();
    }

    int32_t run() {
        mv_app *a = get();
        int32_t code = 0;
        running_ = true;
        {
            nb::gil_scoped_release release;
            code = mv_app_run(a);
        }
        running_ = false;
        raise_pending();
        return code;
    }
    // One turn of the loop: None to go on, else the exit code.
    std::optional<int32_t> step(uint32_t timeout_ms) {
        mv_app *a = get();
        int32_t code = 0;
        bool more = false;
        {
            nb::gil_scoped_release release;
            more = mv_app_step(a, timeout_ms, &code);
        }
        raise_pending();
        if (more) {
            return std::nullopt;
        }
        return code;
    }
    void quit(int32_t code) { mv_app_quit(get(), code); }

    // Keep a callable for `owner`; one that is already in a non-zero slot
    // is replaced.
    Callback *keep(nb::object fn, const void *owner = nullptr, uint64_t slot = NO_SLOT) {
        if (slot != NO_SLOT) {
            retire(owner, slot);
        }
        auto cb = std::make_unique<Callback>();
        cb->app = this;
        cb->fn = std::move(fn);
        cb->owner = owner;
        cb->slot = slot;
        return callbacks_.emplace(owner, std::move(cb))->second.get();
    }
    // The C object is gone (or replaced the callback): never call these
    // again, and free them from the top of the loop.
    void retire(const void *owner, uint64_t slot = NO_SLOT) {
        auto range = callbacks_.equal_range(owner);
        for (auto it = range.first; it != range.second;) {
            it = slot == NO_SLOT || it->second->slot == slot ? retire_at(it) : std::next(it);
        }
    }
    void retire(Callback *cb) {
        auto range = callbacks_.equal_range(cb->owner);
        for (auto it = range.first; it != range.second; ++it) {
            if (it->second.get() == cb) {
                retire_at(it);
                return;
            }
        }
    }
    size_t callback_count() const { return callbacks_.size(); }
    void purge() {
        purge_posted_ = false;
        const auto gone = std::move(retired_);
        retired_.clear();
    }

    // Called with the GIL held, from a C callback.
    void callback_failed(nb::python_error &e) {
        if (!pending_) {
            pending_ = std::make_unique<nb::python_error>(std::move(e));
            if (app_ != nullptr && running_) {
                mv_app_quit(app_, 1); // stop App.run; re-raised there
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
    // never mistaken for the old widget, and the Python object that stands
    // for the widget.
    struct Live {
        uint64_t generation = 0;
        uint32_t kind = 0;
        nb::object object;
        std::optional<mv_layout_style> layout; // before the first set_layout
        std::unique_ptr<Cells> cells;          // rows given as a list
    };
    uint64_t track(mv_widget *w) {
        const uint32_t kind = mv_widget_get_kind(w);
        auto it = live_.find(w);
        if (it != live_.end() && it->second.kind == kind) {
            return it->second.generation;
        }
        Live entry;
        entry.generation = ++generation_;
        entry.kind = kind;
        std::swap(live_[w], entry);
        return generation_;
    }
    Live *live(mv_widget *w) {
        auto it = live_.find(w);
        return it != live_.end() ? &it->second : nullptr;
    }
    bool is_live(mv_widget *w, uint64_t gen) const {
        auto it = live_.find(w);
        return app_ != nullptr && it != live_.end() && it->second.generation == gen;
    }
    void clear() { destroy(); }

    // Garbage collector support: callbacks may refer back to widgets, and
    // widgets keep the App alive.
    int traverse(visitproc visit, void *arg) const {
        for (const auto &c : callbacks_) {
            Py_VISIT(c.second->fn.ptr());
            Py_VISIT(c.second->fn2.ptr());
        }
        for (const auto &cb : retired_) {
            Py_VISIT(cb->fn.ptr());
            Py_VISIT(cb->fn2.ptr());
        }
        for (const auto &l : live_) {
            Py_VISIT(l.second.object.ptr());
        }
        return 0;
    }

    // The widget and its descendants, to forget them once they are destroyed.
    static void collect(mv_widget *w, std::vector<mv_widget *> &out) {
        out.push_back(w);
        const size_t n = mv_widget_child_count(w);
        for (size_t i = 0; i < n; ++i) {
            collect(mv_widget_child_at(w, i), out);
        }
    }
    // `destroyed` false: the C widgets still live for a while (an exit
    // transition) and may ask for rows or call back until the App goes.
    void forget(const std::vector<mv_widget *> &widgets, bool destroyed = true) {
        std::vector<nb::object> objects; // freed last: that can run Python code
        for (mv_widget *w : widgets) {
            auto it = live_.find(w);
            if (it != live_.end()) {
                objects.push_back(std::move(it->second.object));
                if (!destroyed && it->second.cells) {
                    leaving_cells_.push_back(std::move(it->second.cells));
                }
                live_.erase(it);
            }
            if (destroyed) {
                retire(w);
            }
        }
    }

  private:
    static constexpr uint64_t NO_SLOT = UINT64_MAX;
    using Callbacks = std::unordered_multimap<const void *, std::unique_ptr<Callback>>;

    Callbacks::iterator retire_at(Callbacks::iterator it) {
        it->second->retired = true;
        retired_.push_back(std::move(it->second));
        if (!purge_posted_ && app_ != nullptr) {
            purge_posted_ = mv_app_post(app_, purge_task, this) == MV_OK;
        }
        return callbacks_.erase(it);
    }

    mv_app *app_ = nullptr;
    Callbacks callbacks_;
    std::vector<std::unique_ptr<Callback>> retired_;
    std::vector<std::unique_ptr<Cells>> leaving_cells_;
    std::thread::id thread_ = std::this_thread::get_id();
    bool purge_posted_ = false;
    std::unique_ptr<nb::python_error> pending_;
    bool running_ = false;
    std::unordered_map<mv_widget *, Live> live_;
    uint64_t generation_ = 0;
};

// Run a Python callable from C: GIL taken, errors kept for later.
template <typename F> void call_python(Callback *cb, F &&invoke) {
    nb::gil_scoped_acquire acquire;
    if (cb->retired) {
        return;
    }
    // `cb` may be freed before invoke() returns: a one-shot callback, or
    // one that destroys its own widget and then runs a nested loop.
    App *app = cb->app;
    const nb::object fn = cb->fn;
    const nb::object fn2 = cb->fn2;
    try {
        invoke();
    } catch (nb::python_error &e) {
        app->callback_failed(e);
    } catch (const std::exception &e) {
        nb::python_error err = [&] {
            PyErr_SetString(PyExc_RuntimeError, e.what());
            return nb::python_error();
        }();
        app->callback_failed(err);
    }
}

void purge_task(mv_app *, void *userdata) {
    nb::gil_scoped_acquire acquire;
    static_cast<App *>(userdata)->purge();
}

void task_trampoline(mv_app *, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    call_python(cb, [&] { cb->fn(); });
}

// Runs once: App.post and timers without an interval.
void once_trampoline(mv_app *, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    call_python(cb, [&] {
        const nb::object fn = cb->fn;
        cb->app->retire(cb);
        fn();
    });
}

// ---- Widget ------------------------------------------------------------------------------

size_t list_cells_trampoline(size_t index, char *buffer, size_t size, void *userdata) {
    const auto &rows = static_cast<const Cells *>(userdata)->rows;
    static const std::string none;
    return copy_out(index < rows.size() && !rows[index].empty() ? rows[index][0] : none, buffer, size);
}

size_t table_cells_trampoline(size_t row, size_t col, char *buffer, size_t size, void *userdata) {
    const auto &rows = static_cast<const Cells *>(userdata)->rows;
    static const std::string none;
    return copy_out(row < rows.size() && col < rows[row].size() ? rows[row][col] : none, buffer, size);
}

class Widget {
  public:
    Widget(nb::object app_obj, App *app, mv_widget *w) : app_obj_(std::move(app_obj)), app_(app), w_(w) {
        gen_ = app_->track(w);
    }

    mv_widget *get() const {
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

    // The Python object that stands for this widget (None: none yet).
    nb::object object() const {
        App::Live *l = alive() ? app_->live(w_) : nullptr;
        return l != nullptr && l->object.is_valid() ? l->object : nb::none();
    }
    void set_object(nb::object o) {
        get();
        app_->live(w_)->object = std::move(o);
    }
    // The widget's own layout with `fields` changed, so a field left out
    // goes back to what the widget had before the first call.
    void set_layout(const nb::dict &fields) {
        mv_layout_style now{};
        now.struct_size = sizeof(now);
        check(mv_widget_get_layout_style(get(), &now), "mv_widget_get_layout_style");
        std::optional<mv_layout_style> &base = app_->live(w_)->layout;
        if (!base) {
            base = now;
        }
        mv_layout_style st = *base;
        st.display = now.display; // hidden widgets stay hidden
        miyov_py::update_layout_style(st, fields);
        check(mv_widget_set_layout_style(w_, &st), "mv_widget_set_layout_style");
    }

    // Show copied rows; the old ones are freed once the widget has the new.
    void set_cells(std::vector<std::vector<std::string>> rows, bool table) {
        mv_widget *w = get();
        auto cells = std::make_unique<Cells>();
        cells->rows = std::move(rows);
        const size_t n = cells->rows.size();
        check(table ? mv_table_set_source(w, n, table_cells_trampoline, cells.get())
                    : mv_list_view_set_source(w, n, list_cells_trampoline, cells.get()),
              table ? "mv_table_set_source" : "mv_list_view_set_source");
        app_->live(w)->cells = std::move(cells);
        app_->retire(w, SLOT_SOURCE);
    }

    Widget wrap(mv_widget *w) const { return Widget(app_obj_, app_, w); }
    std::optional<Widget> wrap_or_none(mv_widget *w) const {
        if (w == nullptr) {
            return std::nullopt;
        }
        return wrap(w);
    }

    void destroy() {
        mv_widget *w = get();
        std::vector<mv_widget *> gone;
        App::collect(w, gone);
        mv_widget_destroy(w);
        app_->forget(gone);
    }

  private:
    nb::object app_obj_;
    App *app_;
    mv_widget *w_;
    uint64_t gen_ = 0;
};

void widget_trampoline(mv_widget *, uint32_t, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    call_python(cb, [&] { cb->fn(); });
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

bool shortcut_trampoline(mv_ui_window *, uint32_t, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    bool handled = true;
    call_python(cb, [&] {
        nb::object r = cb->fn();
        handled = r.is_none() || nb::cast<bool>(r);
    });
    return handled;
}

// ---- accessibility snapshot --------------------------------------------------------------

nb::dict a11y_info(const mv_a11y_node *n) {
    nb::dict d;
    d["id"] = mv_a11y_node_get_id(n);
    d["role"] = mv_a11y_node_get_role(n);
    d["label"] = read_text([&](char *b, size_t s) { return mv_a11y_node_get_label(n, b, s); });
    d["value"] = read_text([&](char *b, size_t s) { return mv_a11y_node_get_value(n, b, s); });
    d["description"] = read_text([&](char *b, size_t s) { return mv_a11y_node_get_description(n, b, s); });
    d["language"] = read_text([&](char *b, size_t s) { return mv_a11y_node_get_language(n, b, s); });
    d["state"] = mv_a11y_node_get_state(n);
    d["level"] = mv_a11y_node_get_level(n);
    d["shortcut"] = read_text([&](char *b, size_t s) { return mv_a11y_node_get_keyboard_shortcut(n, b, s); });
    uint32_t row = 0;
    uint32_t col = 0;
    if (mv_a11y_node_get_table_index(n, &row, &col) == MV_OK) {
        d["row_index"] = row;
        d["column_index"] = col;
    }
    double v = 0.0;
    if (mv_a11y_node_get_numeric_value(n, &v) == MV_OK) {
        d["numeric_value"] = v;
    }
    nb::list children;
    for (size_t i = 0; i < mv_a11y_node_child_count(n); ++i) {
        children.append(mv_a11y_node_get_id(mv_a11y_node_child_at(n, i)));
    }
    d["children"] = children;
    return d;
}

void collect_a11y(const mv_a11y_node *n, nb::list &out) {
    for (size_t i = 0; i < mv_a11y_node_child_count(n); ++i) {
        const mv_a11y_node *c = mv_a11y_node_child_at(n, i);
        nb::dict d = a11y_info(c);
        d["parent"] = mv_a11y_node_get_id(n);
        out.append(d);
        collect_a11y(c, out);
    }
}

// ---- Window -------------------------------------------------------------------------------

mv_event make_event(uint32_t type) {
    mv_event e{};
    e.struct_size = sizeof(e);
    e.type = type;
    return e;
}

class Window {
  public:
    Window(nb::object app_obj, const std::string &title, int32_t width, int32_t height, uint32_t chrome, uint32_t flags)
        : app_obj_(std::move(app_obj)), app_(nb::cast<App *>(app_obj_)) {
        mv_ui_window_desc d{};
        d.struct_size = sizeof(d);
        d.title = title.c_str();
        d.width = width;
        d.height = height;
        d.chrome = chrome;
        d.flags = flags;
        mv_ui_window *w = nullptr;
        {
            nb::gil_scoped_release release;
            const mv_result r = mv_ui_window_create(app_->get(), &d, &w);
            if (r != MV_OK) {
                nb::gil_scoped_acquire acquire;
                check(r, "mv_ui_window_create");
            }
        }
        win_ = w;
        app_->user_windows.insert(w);
    }

    // Still one of the app's open windows (mv_app_window_* list only those).
    bool is_open() const {
        if (win_ == nullptr || !app_obj_.is_valid() || !app_->alive()) {
            return false;
        }
        mv_app *a = app_->get();
        for (size_t i = 0; i < mv_app_window_count(a); ++i) {
            if (mv_app_window_at(a, i) == win_) {
                return true;
            }
        }
        return false;
    }

    // A window the App made itself (pop-out, built-in dialog).
    Window(nb::object app_obj, App *app, mv_ui_window *w) : app_obj_(std::move(app_obj)), app_(app), win_(w) {}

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

    mv_ui_window *get() const {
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
    Widget root() const { return Widget(app_obj_, app_, mv_ui_window_root(get())); }

    void destroy() {
        mv_ui_window *w = get();
        std::vector<mv_widget *> gone;
        App::collect(mv_ui_window_root(w), gone);
        mv_ui_window_destroy(w);
        app_->forget(gone);
        app_->retire(w);
        app_->user_windows.erase(w);
        win_ = nullptr;
    }
    void show() { check(mv_ui_window_show(get()), "mv_ui_window_show"); }
    void update() {
        if (!is_open()) {
            return; // closed by the input just sent (a dialog answered, a pop-out docked)
        }
        mv_ui_window *w = get();
        mv_result r = MV_OK;
        {
            nb::gil_scoped_release release; // layout, paint, a11y publish
            r = mv_ui_window_update(w);
        }
        app_->raise_pending();
        check(r, "mv_ui_window_update");
    }
    void set_title(const std::string &t) { check(mv_ui_window_set_title(get(), t.c_str()), "set_title"); }
    void set_chrome(uint32_t c) { check(mv_ui_window_set_chrome(get(), c), "set_chrome"); }
    uint32_t chrome() const { return mv_ui_window_get_chrome(get()); }
    std::string theme() const { return mv_ui_window_theme(get()); }
    std::optional<Widget> focus() const {
        mv_widget *f = mv_ui_window_get_focus(get());
        if (f == nullptr) {
            return std::nullopt;
        }
        return Widget(app_obj_, app_, f);
    }
    void focus_next(bool backward) {
        check(mv_ui_window_focus_next(get(), backward), "focus_next");
        app_->raise_pending();
    }
    uint32_t add_shortcut(uint32_t key, uint32_t mods, nb::object fn) {
        mv_ui_window *w = get();
        Callback *cb = app_->keep(std::move(fn), w);
        uint32_t id = 0;
        const mv_result r = mv_ui_window_add_shortcut(w, key, mods, shortcut_trampoline, cb, &id);
        if (r != MV_OK) {
            app_->retire(cb);
        }
        check(r, "add_shortcut");
        cb->slot = id;
        return id;
    }
    void remove_shortcut(uint32_t id) {
        check(mv_ui_window_remove_shortcut(get(), id), "remove_shortcut");
        app_->retire(win_, id);
    }

    // ---- input injection (tests, automation, embedding) ----
    bool dispatch(const mv_event &e) {
        if (!is_open()) {
            return false; // e.g. the key release after a press that closed it
        }
        mv_ui_window *w = get();
        bool consumed = false;
        {
            nb::gil_scoped_release release;
            consumed = mv_ui_window_dispatch_event(w, &e);
        }
        app_->raise_pending();
        return consumed;
    }
    bool key_event(uint32_t keycode, bool pressed, uint32_t mods) {
        mv_event e = make_event(MV_EVENT_KEY);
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
            mv_event e = make_event(MV_EVENT_TEXT_INPUT);
            std::memcpy(e.data.text.utf8, text.data() + i, n);
            e.data.text.utf8[n] = '\0';
            dispatch(e);
            i += n;
        }
        update();
    }
    void mouse_move(float x, float y) {
        mv_event m = make_event(MV_EVENT_MOUSE_MOVE);
        m.data.mouse.position = mv_point{x, y};
        dispatch(m);
        update();
    }
    void click(float x, float y, uint32_t button, uint32_t clicks) {
        mv_event m = make_event(MV_EVENT_MOUSE_MOVE);
        m.data.mouse.position = mv_point{x, y};
        dispatch(m);
        mv_event b = make_event(MV_EVENT_MOUSE_BUTTON);
        b.data.mouse.position = mv_point{x, y};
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
        mv_a11y_tree *t = mv_ui_window_a11y_tree(get());
        const mv_a11y_node *n = mv_a11y_tree_find(t, mv_a11y_tree_get_focus(t));
        if (n == nullptr) {
            return std::nullopt;
        }
        return a11y_info(n);
    }
    nb::list a11y_nodes() const {
        nb::list out;
        mv_a11y_tree *t = mv_ui_window_a11y_tree(get());
        const mv_a11y_node *root = mv_a11y_tree_root(t);
        nb::dict d = a11y_info(root);
        d["parent"] = nb::none();
        out.append(d);
        collect_a11y(root, out);
        return out;
    }
    void a11y_action(uint64_t node_id, uint32_t action, std::optional<std::string> value) {
        mv_a11y_action_request r{};
        r.struct_size = sizeof(r);
        r.action = action;
        r.target = node_id;
        r.value_utf8 = value ? value->c_str() : nullptr;
        check(mv_a11y_tree_dispatch_action(mv_ui_window_a11y_tree(get()), &r), "a11y_action");
        update();
    }
    nb::dict frame_stats() const {
        mv_ui_frame_stats s{};
        s.struct_size = sizeof(s);
        check(mv_ui_window_get_frame_stats(get(), &s), "frame_stats");
        nb::dict d;
        d["frames"] = s.frames;
        d["last_frame_ms"] = s.last_frame_ms;
        d["worst_frame_ms"] = s.worst_frame_ms;
        d["last_layout_ms"] = s.last_layout_ms;
        d["last_widgets_painted"] = s.last_widgets_painted;
        d["last_present_ns"] = s.last_present_ns;
        d["last_input_ns"] = s.last_input_ns;
        return d;
    }

  private:
    nb::object app_obj_;
    App *app_;
    mv_ui_window *win_ = nullptr;
};

// ---- Widget methods ----------------------------------------------------------------------

Widget add_child(Widget &self, uint32_t kind, std::optional<std::string> text) {
    mv_widget *out = nullptr;
    check(mv_widget_create(self.get(), kind, &out), "mv_widget_create");
    if (text) {
        check(mv_widget_set_text(out, text->c_str()), "mv_widget_set_text");
    }
    return self.wrap(out);
}

uint32_t connect(Widget &self, uint32_t signal, nb::object fn) {
    if (!PyCallable_Check(fn.ptr())) {
        throw nb::type_error("callback must be callable");
    }
    mv_widget *w = self.get();
    Callback *cb = self.app()->keep(std::move(fn), w);
    uint32_t id = 0;
    const mv_result r = mv_widget_connect(w, signal, widget_trampoline, cb, &id);
    if (r != MV_OK) {
        self.app()->retire(cb);
    }
    check(r, "mv_widget_connect");
    cb->slot = SLOT_CONNECTION | id;
    return id;
}


// ---- Phase 5: windows, pop-outs, drag and drop, dialogs ---------------------------------

std::optional<Window> wrap_window(const nb::object &app_obj, App *app, mv_ui_window *w) {
    if (w == nullptr) {
        return std::nullopt;
    }
    return Window(app_obj, app, w);
}

// Drag source: fn = provide() -> None | (text, files, actions);
// fn2 = finished(action) or None.
bool drag_provide_trampoline(mv_widget *, mv_drag_data *data, uint32_t *actions, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    // Copied by the framework right after this returns.
    static thread_local std::string text;
    static thread_local std::vector<std::string> files;
    static thread_local std::vector<const char *> ptrs;
    bool start = false;
    call_python(cb, [&] {
        nb::object r = cb->fn();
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

void drag_finished_trampoline(mv_widget *, uint32_t action, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    if (!cb->fn2.is_valid() || cb->fn2.is_none()) {
        return;
    }
    call_python(cb, [&] { cb->fn2(action); });
}

uint32_t drop_trampoline(mv_widget *, const mv_drop_event *ev, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    uint32_t answer = MV_DRAG_ACTION_NONE;
    call_python(cb, [&] {
        // The App's Python object is alive while its widgets call back.
        nb::object app_ref = nb::borrow(nb::find(cb->app));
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
        if (ev->type == MV_EVENT_DROP) {
            d["text"] = ev->text != nullptr ? nb::object(nb::str(ev->text)) : nb::none();
            nb::list files;
            for (uint32_t i = 0; i < ev->file_count; ++i) {
                files.append(nb::str(ev->files[i]));
            }
            d["files"] = files;
        }
        nb::object r = cb->fn(d);
        answer = r.is_none() ? static_cast<uint32_t>(MV_DRAG_ACTION_NONE) : nb::cast<uint32_t>(r);
    });
    return answer;
}

void ui_dialog_trampoline(const mv_dialog_result *r, void *userdata) {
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
        const nb::object fn = cb->fn;
        cb->app->retire(cb); // runs once
        fn(d);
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

namespace miyov_py {
void check_result(mv_result r, const char *what) { check(r, what); }
void register_core(nb::module_ &m);
} // namespace miyov_py

NB_MODULE(_miyov, m) {
    m.doc() = "MiyovUI native module: Framework mode (Layer 2) widgets, windows and the app loop.";
    // A daemon thread that still runs when Python exits keeps objects alive.
    // That is the app's business; only our tests want to hear about it.
    nb::set_leak_warnings(std::getenv("MIYOV_LEAK_WARNINGS") != nullptr);
    m.def("api_version", &mv_api_version, "Runtime C ABI version (packed major.minor.patch).");
    m.def("api_version_string", &mv_api_version_string, "Runtime C ABI version as text.");
    nb::module_ core = m.def_submodule("core", "Library mode (Layer 1).");
    miyov_py::register_core(core);

    // ---- App ----
    nb::class_<App> app_cls(m, "App", "The application: owns windows and runs the loop (mv_app).",
                            nb::type_slots(gc_slots<App>()));
    app_cls
        .def("__init__",
             [](App *self, const std::string &name, uint32_t chrome_preset, const std::string &theme) {
                 new (self) App(name, chrome_preset, theme);
             },
             nb::arg("name") = "MiyovUI", nb::arg("chrome") = static_cast<uint32_t>(MV_CHROME_NATIVE),
             nb::arg("theme") = "")
        .def("run", &App::run, "Run the loop until quit() or the last window closes (GIL released).")
        .def("step", &App::step, nb::arg("timeout_ms") = 0U,
             "One turn of the loop, waiting at most timeout_ms (GIL released): None to go on, else the exit code.")
        .def("post",
             [](App &a, nb::object fn) {
                 mv_app *p = a.get();
                 Callback *cb = a.keep(std::move(fn));
                 const mv_result r = mv_app_post(p, once_trampoline, cb);
                 if (r != MV_OK) {
                     a.retire(cb);
                 }
                 check(r, "mv_app_post");
             },
             "Thread-safe: run fn() on the UI thread soon.")
        .def_prop_ro("callback_count", &App::callback_count, "Python callables the App keeps (tests).")
        .def_prop_ro("alive", &App::alive)
        .def("quit", &App::quit, nb::arg("exit_code") = 0)
        .def("destroy", &App::destroy, "Destroy every window and widget now.")
        .def("set_theme", [](App &a, const std::string &t) { check(mv_app_set_theme(a.get(), t.c_str()), "set_theme"); })
        .def_prop_ro("theme", [](App &a) { return std::string(mv_app_get_theme(a.get())); })
        .def("set_dark", [](App &a, bool dark) {
            check(mv_app_set_color_scheme(a.get(), dark ? MV_COLOR_SCHEME_DARK : MV_COLOR_SCHEME_LIGHT), "set_color_scheme");
        })
        .def_prop_ro("is_dark", [](App &a) { return mv_app_get_color_scheme(a.get()) == MV_COLOR_SCHEME_DARK; })
        .def("register_font", [](App &a, const std::string &family, const std::string &path) {
            check(mv_font_register_file(mv_app_text_context(a.get()), family.c_str(), path.c_str()),
                  "mv_font_register_file");
        }, nb::arg("family"), nb::arg("path"))
        .def("register_font_data", [](App &a, const std::string &family, const nb::bytes &data) {
            check(mv_font_register_memory(mv_app_text_context(a.get()), family.c_str(), data.c_str(), data.size()),
                  "mv_font_register_memory");
        }, nb::arg("family"), nb::arg("data"))
        .def("set_font_family", [](App &a, const std::string &f) {
            check(mv_app_set_font_family(a.get(), f.c_str()), "set_font_family");
        })
        .def("add_timer",
             [](App &a, uint32_t delay_ms, uint32_t interval_ms, nb::object fn) {
                 mv_app *p = a.get();
                 Callback *cb = a.keep(std::move(fn), &timer_owner);
                 uint32_t id = 0;
                 const mv_result r = mv_app_add_timer(p, delay_ms, interval_ms,
                                                      interval_ms == 0U ? once_trampoline : task_trampoline, cb, &id);
                 if (r != MV_OK) {
                     a.retire(cb);
                 }
                 check(r, "add_timer");
                 cb->slot = id;
                 return id;
             },
             nb::arg("delay_ms"), nb::arg("interval_ms"), nb::arg("callback"),
             "Call `callback()` after delay_ms, then every interval_ms if non-zero.")
        .def("remove_timer", [](App &a, uint32_t id) {
            check(mv_app_remove_timer(a.get(), id), "remove_timer");
            a.retire(&timer_owner, id);
        })
        // ---- Phase 5 ----
        .def_prop_ro("windows", [](nb::object self) {
            App &a = nb::cast<App &>(self);
            std::vector<Window> out;
            for (size_t i = 0; i < mv_app_window_count(a.get()); ++i) {
                out.emplace_back(self, &a, mv_app_window_at(a.get(), i));
            }
            return out;
        }, "Open windows (pop-outs and built-in dialogs included).")
        .def("set_quit_on_last_window_closed", [](App &a, bool quit) {
            check(mv_app_set_quit_on_last_window_closed(a.get(), quit), "set_quit_on_last_window_closed");
        })
        .def_prop_ro("drag_active", [](App &a) { return mv_app_drag_active(a.get()); })
        .def("file_dialog",
             [](nb::object self, nb::object callback, uint32_t dialog_kind, std::optional<Window *> parent,
                std::optional<std::string> title, std::optional<std::string> folder,
                std::optional<std::string> file_name,
                std::optional<std::vector<std::pair<std::string, std::string>>> filters, uint32_t filter_index,
                bool multiple) {
                 App &a = nb::cast<App &>(self);
                 std::vector<mv_file_filter> f;
                 if (filters) {
                     for (const auto &p : *filters) {
                         f.push_back(mv_file_filter{p.first.c_str(), p.second.c_str()});
                     }
                 }
                 mv_file_dialog_desc d{};
                 d.struct_size = sizeof(d);
                 d.kind = dialog_kind;
                 d.flags = multiple ? static_cast<uint32_t>(MV_FILE_DIALOG_MULTIPLE) : 0U;
                 d.title = title ? title->c_str() : nullptr;
                 d.folder = folder ? folder->c_str() : nullptr;
                 d.file_name = file_name ? file_name->c_str() : nullptr;
                 d.filters = f.empty() ? nullptr : f.data();
                 d.filter_count = static_cast<uint32_t>(f.size());
                 d.filter_index = filter_index;
                 mv_ui_window *pw = parent && *parent != nullptr ? (*parent)->get() : nullptr;
                 Callback *cb = a.keep(std::move(callback));
                 mv_result r = MV_OK;
                 {
                     nb::gil_scoped_release release; // a built-in dialog lays out its window
                     r = mv_ui_file_dialog_show(a.get(), pw, &d, ui_dialog_trampoline, cb);
                 }
                 if (r != MV_OK) {
                     a.retire(cb);
                 }
                 a.raise_pending();
                 check(r, "mv_ui_file_dialog_show");
             },
             nb::arg("callback"), nb::arg("kind") = 0U, nb::arg("parent") = nb::none(), nb::arg("title") = nb::none(),
             nb::arg("folder") = nb::none(), nb::arg("file_name") = nb::none(), nb::arg("filters") = nb::none(),
             nb::arg("filter_index") = 0U, nb::arg("multiple") = false,
             "Native file dialog, or MiyovUI's own where the desktop has none; callback(result: dict).")
        .def("message_box",
             [](nb::object self, nb::object callback, const std::string &message, std::optional<Window *> parent,
                std::optional<std::string> title, std::optional<std::string> detail, uint32_t icon, uint32_t buttons,
                uint32_t default_button) {
                 App &a = nb::cast<App &>(self);
                 mv_message_box_desc d{};
                 d.struct_size = sizeof(d);
                 d.title = title ? title->c_str() : nullptr;
                 d.message = message.c_str();
                 d.detail = detail ? detail->c_str() : nullptr;
                 d.icon = icon;
                 d.buttons = buttons;
                 d.default_button = default_button;
                 mv_ui_window *pw = parent && *parent != nullptr ? (*parent)->get() : nullptr;
                 Callback *cb = a.keep(std::move(callback));
                 mv_result r = MV_OK;
                 {
                     nb::gil_scoped_release release;
                     r = mv_ui_message_box_show(a.get(), pw, &d, ui_dialog_trampoline, cb);
                 }
                 if (r != MV_OK) {
                     a.retire(cb);
                 }
                 a.raise_pending();
                 check(r, "mv_ui_message_box_show");
             },
             nb::arg("callback"), nb::arg("message"), nb::arg("parent") = nb::none(), nb::arg("title") = nb::none(),
             nb::arg("detail") = nb::none(), nb::arg("icon") = 0U, nb::arg("buttons") = 0U,
             nb::arg("default_button") = 0U, "Native message box, or MiyovUI's own; callback(result: dict).")
        .def("__enter__", [](nb::object self) { return self; })
        .def("__exit__", [](App &a, nb::args) { a.destroy(); });

    // ---- Window ----
    nb::class_<Window> win_cls(m, "Window", "A framework window (mv_ui_window) with a root column widget.",
                               nb::type_slots(gc_slots<Window>()));
    win_cls
        .def("__init__",
             [](Window *self, nb::object app, const std::string &title, int32_t width, int32_t height,
                uint32_t chrome_preset, uint32_t flags) {
                 new (self) Window(app, title, width, height, chrome_preset, flags);
             },
             nb::arg("app"), nb::arg("title") = "", nb::arg("width") = 800, nb::arg("height") = 600,
             nb::arg("chrome") = static_cast<uint32_t>(MV_CHROME_APP_DEFAULT), nb::arg("flags") = static_cast<uint32_t>(MV_WINDOW_RESIZABLE))
        .def_prop_ro("root", &Window::root)
        .def_prop_ro("id", &Window::id)
        .def_prop_ro("app", [](Window &w) { return w.app_obj(); })
        .def("reset_frame_stats", [](Window &w) { mv_ui_window_reset_frame_stats(w.get()); })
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
        .def("click", &Window::click, nb::arg("x"), nb::arg("y"), nb::arg("button") = static_cast<uint32_t>(MV_MOUSE_LEFT),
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
                     [](const Window &w) { return wrap_window(w.app_obj(), w.app(), mv_ui_window_get_owner(w.get())); },
                     [](Window &w, std::optional<Window *> o) {
                         check(mv_ui_window_set_owner(w.get(), o && *o != nullptr ? (*o)->get() : nullptr), "set_owner");
                     }, nb::arg("owner").none())
        .def_prop_ro("drop_highlight", [](const Window &w) {
            mv_widget *h = mv_ui_window_drop_highlight(w.get());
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
                 mv_drag_data d{};
                 d.struct_size = sizeof(d);
                 d.text = text ? text->c_str() : nullptr;
                 d.text_length = text ? text->size() : 0;
                 d.files = ptrs.empty() ? nullptr : ptrs.data();
                 d.file_count = static_cast<uint32_t>(ptrs.size());
                 const bool has = text.has_value() || files.has_value();
                 check(mv_window_simulate_drop(mv_ui_window_native(w.get()), type, mv_point{x, y}, has ? &d : nullptr,
                                               actions),
                       "mv_window_simulate_drop");
                 {
                     nb::gil_scoped_release release;
                     mv_poll_events(); // dispatch the queued drag event
                 }
                 w.update();
             },
             nb::arg("type"), nb::arg("x"), nb::arg("y"), nb::arg("text") = nb::none(), nb::arg("files") = nb::none(),
             nb::arg("actions") = 0U, "Tests: deliver an OS drag event (miyov.core.Event.DRAG_ENTER ... DROP).")
        .def_prop_ro("is_open", &Window::is_open)
        .def_prop_ro("refresh_rate",
                     [](Window &w) { return mv_window_get_refresh_rate(mv_ui_window_native(w.get())); })
        .def("close", [](Window &w) {
            mv_event e = make_event(MV_EVENT_CLOSE_REQUESTED);
            w.dispatch(e);
            w.app()->raise_pending();
        }, "Close as the close button would (pop-outs dock, dialogs cancel).");

    // ---- Widget ----
    nb::class_<Widget> widget_cls(m, "Widget", "A widget in a window's tree (mv_widget).",
                                  nb::type_slots(gc_slots<Widget>()));
    widget_cls
        .def("__eq__", [](const Widget &a, nb::handle b) {
            return nb::isinstance<Widget>(b) && a.id() == nb::cast<const Widget &>(b).id();
        })
        .def("__hash__", [](const Widget &a) { return static_cast<Py_hash_t>(a.id()); })
        .def("__repr__", [](const Widget &w) {
            if (!w.alive()) {
                return std::string("<miyov.Widget (destroyed)>");
            }
            return "<miyov.Widget kind=" + std::to_string(mv_widget_get_kind(w.get())) + ">";
        })
        .def_prop_ro("alive", &Widget::alive)
        .def("add", &add_child, nb::arg("kind"), nb::arg("text") = nb::none(), "Create a child widget.")
        .def("destroy", &Widget::destroy)
        .def_prop_ro("kind", [](Widget &w) { return mv_widget_get_kind(w.get()); })
        .def_prop_ro("parent", [](Widget &w) { return w.wrap_or_none(mv_widget_parent(w.get())); })
        .def_prop_ro("children", [](Widget &w) {
            std::vector<Widget> out;
            mv_widget *p = w.get();
            for (size_t i = 0; i < mv_widget_child_count(p); ++i) {
                out.push_back(w.wrap(mv_widget_child_at(p, i)));
            }
            return out;
        })
        .def_prop_rw("text",
                     [](Widget &w) {
                         mv_widget *p = w.get();
                         return read_text([&](char *b, size_t s) { return mv_widget_get_text(p, b, s); });
                     },
                     [](Widget &w, const std::string &t) {
                         check(mv_widget_set_text(w.get(), t.c_str()), "set_text");
                         w.app()->raise_pending();
                     })
        .def_prop_rw("value", [](Widget &w) { return mv_widget_get_value(w.get()); },
                     [](Widget &w, double v) {
                         check(mv_widget_set_value(w.get(), v), "set_value");
                         w.app()->raise_pending();
                     })
        .def_prop_rw("enabled", [](Widget &w) { return mv_widget_is_enabled(w.get()); },
                     [](Widget &w, bool e) { check(mv_widget_set_enabled(w.get(), e), "set_enabled"); })
        .def_prop_rw("visible", [](Widget &w) { return mv_widget_is_visible(w.get()); },
                     [](Widget &w, bool v) { check(mv_widget_set_visible(w.get(), v), "set_visible"); })
        .def("set_placeholder", [](Widget &w, const std::string &t) {
            check(mv_widget_set_placeholder(w.get(), t.c_str()), "set_placeholder");
        })
        .def("set_accessible_label", [](Widget &w, std::optional<std::string> t) {
            check(mv_widget_set_accessible_label(w.get(), t ? t->c_str() : nullptr), "set_accessible_label");
        })
        .def("set_tooltip", [](Widget &w, std::optional<std::string> t) {
            mv_widget *p = w.get();
            std::vector<mv_widget *> gone;
            if (!t || t->empty()) {
                for (size_t i = 0; i < mv_widget_child_count(p); ++i) {
                    mv_widget *c = mv_widget_child_at(p, i);
                    if (mv_widget_get_kind(c) == MV_WIDGET_TOOLTIP) {
                        App::collect(c, gone);
                    }
                }
            }
            check(mv_widget_set_tooltip(p, t ? t->c_str() : nullptr), "set_tooltip");
            w.app()->forget(gone);
        })
        .def("set_range", [](Widget &w, double mn, double mx, double step) {
            check(mv_widget_set_range(w.get(), mn, mx, step), "set_range");
        }, nb::arg("min"), nb::arg("max"), nb::arg("step") = 0.0)
        .def("set_size", [](Widget &w, float width, float height) {
            check(mv_widget_set_size(w.get(), width, height), "set_size");
        }, nb::arg("width"), nb::arg("height") = 0.0f)
        .def_prop_ro("frame", [](Widget &w) {
            mv_rect f{};
            check(mv_widget_get_frame(w.get(), &f), "get_frame");
            return std::make_tuple(f.x, f.y, f.width, f.height);
        })
        .def("add_item", [](Widget &w, const std::string &t) { check(mv_widget_add_item(w.get(), t.c_str()), "add_item"); })
        .def("clear_items", [](Widget &w) { check(mv_widget_clear_items(w.get()), "clear_items"); })
        .def_prop_ro("item_count", [](Widget &w) { return mv_widget_item_count(w.get()); })
        .def("focus", [](Widget &w) {
            check(mv_widget_focus(w.get()), "focus");
            w.app()->raise_pending();
        })
        .def_prop_ro("has_focus", [](Widget &w) { return mv_widget_has_focus(w.get()); })
        .def("open", [](Widget &w, std::optional<std::pair<float, float>> at) {
            mv_point p{0.0f, 0.0f};
            if (at) {
                p = mv_point{at->first, at->second};
            }
            check(mv_widget_open(w.get(), at ? &p : nullptr), "open");
        }, nb::arg("at") = nb::none())
        .def("close", [](Widget &w) { check(mv_widget_close(w.get()), "close"); })
        .def_prop_ro("is_open", [](Widget &w) { return mv_widget_is_open(w.get()); })
        .def("set_context_menu", [](Widget &w, std::optional<Widget> menu) {
            check(mv_widget_set_context_menu(w.get(), menu ? menu->get() : nullptr), "set_context_menu");
        })
        .def_prop_ro("id", &Widget::id)
        .def_prop_ro("app", [](Widget &w) { return w.app_obj(); })
        .def_prop_rw("peer", &Widget::object, &Widget::set_object, nb::arg("peer").none(),
                     "The miyov.Widget that stands for this widget.")
        .def("set_layout", &Widget::set_layout, nb::arg("fields"),
             "Set mv_layout_style fields; the others go back to the widget's own.")
        .def("scroll_into_view", [](Widget &w) { check(mv_widget_scroll_into_view(w.get()), "scroll_into_view"); })
        .def("connect", &connect, nb::arg("signal"), nb::arg("callback"),
             "Call `callback()` on the event (enum mv_widget_event); returns a connection id.")
        .def("disconnect", [](Widget &w, uint32_t id) {
            check(mv_widget_disconnect(w.get(), id), "mv_widget_disconnect");
            w.app()->retire(w.get(), SLOT_CONNECTION | id);
        })
        // ---- Phase 5: windows, pop-outs, drag and drop ----
        .def_prop_ro("window", [](Widget &w) { return wrap_window(w.app_obj(), w.app(), mv_widget_window(w.get())); })
        .def("reparent", [](Widget &w, Widget &parent, int64_t index) {
            mv_widget *c = w.get();
            mv_widget *p = parent.get();
            mv_result r = MV_OK;
            {
                nb::gil_scoped_release release;
                r = mv_widget_reparent(c, p, index < 0 ? SIZE_MAX : static_cast<size_t>(index));
            }
            w.app()->raise_pending();
            check(r, "mv_widget_reparent");
        }, nb::arg("new_parent"), nb::arg("index") = -1, "Move this subtree under new_parent (any window of the app).")
        .def("pop_out", [](Widget &w, std::optional<std::string> title, int32_t width, int32_t height) {
            mv_widget *c = w.get();
            mv_ui_window_desc d{};
            d.struct_size = sizeof(d);
            d.title = title ? title->c_str() : nullptr;
            d.width = width;
            d.height = height;
            d.chrome = MV_CHROME_APP_DEFAULT;
            d.flags = MV_WINDOW_RESIZABLE;
            const bool custom = title.has_value() && width > 0 && height > 0;
            mv_ui_window *out = nullptr;
            mv_result r = MV_OK;
            {
                nb::gil_scoped_release release; // creates and lays out a window
                r = mv_widget_pop_out(c, custom ? &d : nullptr, &out);
            }
            w.app()->raise_pending();
            check(r, "mv_widget_pop_out");
            return Window(w.app_obj(), w.app(), out);
        }, nb::arg("title") = nb::none(), nb::arg("width") = 0, nb::arg("height") = 0,
           "Move this widget into its own window (owned by its window); returns it.")
        .def("dock", [](Widget &w) {
            mv_widget *c = w.get();
            mv_result r = MV_OK;
            {
                nb::gil_scoped_release release;
                r = mv_widget_dock(c);
            }
            w.app()->raise_pending();
            check(r, "mv_widget_dock");
        }, "Put a popped-out widget back where it was.")
        .def_prop_ro("popout_window", [](Widget &w) {
            return wrap_window(w.app_obj(), w.app(), mv_widget_popout_window(w.get()));
        })
        .def("set_drag_source", [](Widget &w, nb::object provide, nb::object finished) {
            if (provide.is_none()) {
                check(mv_widget_set_drag_source(w.get(), nullptr), "mv_widget_set_drag_source");
                w.app()->retire(w.get(), SLOT_DRAG);
                return;
            }
            if (!PyCallable_Check(provide.ptr()) || (!finished.is_none() && !PyCallable_Check(finished.ptr()))) {
                throw nb::type_error("set_drag_source: provide and finished must be callable");
            }
            Callback *cb = w.app()->keep(std::move(provide), w.get(), SLOT_DRAG);
            cb->fn2 = std::move(finished);
            mv_drag_source_desc d{};
            d.struct_size = sizeof(d);
            d.provide = drag_provide_trampoline;
            d.finished = drag_finished_trampoline;
            d.userdata = cb;
            check(mv_widget_set_drag_source(w.get(), &d), "mv_widget_set_drag_source");
        }, nb::arg("provide").none(), nb::arg("finished") = nb::none(),
           "provide() -> None or (text, files, actions); finished(action).")
        .def("set_drop_target", [](Widget &w, uint32_t formats, nb::object fn) {
            if (formats == 0U || fn.is_none()) {
                check(mv_widget_set_drop_target(w.get(), 0U, nullptr, nullptr), "mv_widget_set_drop_target");
                w.app()->retire(w.get(), SLOT_DROP);
                return;
            }
            if (!PyCallable_Check(fn.ptr())) {
                throw nb::type_error("set_drop_target: callback must be callable");
            }
            Callback *cb = w.app()->keep(std::move(fn), w.get(), SLOT_DROP);
            check(mv_widget_set_drop_target(w.get(), formats, drop_trampoline, cb), "mv_widget_set_drop_target");
        }, nb::arg("formats"), nb::arg("callback").none(),
           "callback(event: dict) -> action (miyov.core.DragAction) for ENTER/OVER/DROP.")
        .def("start_keyboard_drag", [](Widget &w) {
            mv_widget *c = w.get();
            mv_result r = MV_OK;
            {
                nb::gil_scoped_release release;
                r = mv_widget_start_keyboard_drag(c);
            }
            w.app()->raise_pending();
            check(r, "mv_widget_start_keyboard_drag");
        }, "What Ctrl+Shift+D does on the focused drag source.")
        .def("a11y", [](Widget &w) { return a11y_info(mv_widget_a11y_node(w.get())); },
             "This widget's accessibility node, as a dict.")
        // ListView
        .def("set_list_source", [](Widget &w, size_t count, nb::object fn) {
            Callback *cb = w.app()->keep(std::move(fn), w.get(), SLOT_SOURCE);
            check(mv_list_view_set_source(w.get(), count, list_trampoline, cb), "set_list_source");
        }, nb::arg("count"), nb::arg("text_fn"), "Rows come from `text_fn(index) -> str` (only rows on screen).")
        .def("list_scroll_to", [](Widget &w, size_t row) { check(mv_list_view_scroll_to(w.get(), row), "list_scroll_to"); })
        .def("set_list_items", [](Widget &w, const std::vector<std::string> &items) {
            std::vector<std::vector<std::string>> rows;
            rows.reserve(items.size());
            for (const std::string &i : items) {
                rows.push_back({i});
            }
            w.set_cells(std::move(rows), false);
        }, nb::arg("items"), "Rows copied from a list; painting them needs no Python.")
        .def("set_table_rows", [](Widget &w, std::vector<std::vector<std::string>> rows) {
            w.set_cells(std::move(rows), true);
        }, nb::arg("rows"), "Cells copied from lists; painting them needs no Python.")
        // TabView
        .def("add_page", [](Widget &w, const std::string &title) {
            mv_widget *page = nullptr;
            check(mv_tab_view_add_page(w.get(), title.c_str(), &page), "add_page");
            return w.wrap(page);
        })
        // TreeView
        .def("add_node", [](Widget &w, uint32_t parent, const std::string &t) {
            uint32_t id = 0;
            check(mv_tree_view_add_node(w.get(), parent, t.c_str(), &id), "add_node");
            return id;
        }, nb::arg("parent"), nb::arg("text"), "Add a tree node under `parent` (0: top level); returns its id.")
        .def("remove_node", [](Widget &w, uint32_t id) { check(mv_tree_view_remove_node(w.get(), id), "remove_node"); })
        .def("clear_nodes", [](Widget &w) { check(mv_tree_view_clear(w.get()), "clear_nodes"); })
        .def("set_node_text", [](Widget &w, uint32_t id, const std::string &t) {
            check(mv_tree_view_set_node_text(w.get(), id, t.c_str()), "set_node_text");
        })
        .def("node_text", [](Widget &w, uint32_t id) {
            mv_widget *p = w.get();
            return read_text([&](char *b, size_t s) { return mv_tree_view_get_node_text(p, id, b, s); });
        })
        .def("set_expanded", [](Widget &w, uint32_t id, bool e) {
            check(mv_tree_view_set_expanded(w.get(), id, e), "set_expanded");
        })
        .def("is_expanded", [](Widget &w, uint32_t id) { return mv_tree_view_is_expanded(w.get(), id); })
        .def_prop_ro("node_count", [](Widget &w) { return mv_tree_view_node_count(w.get()); })
        .def("scroll_to_node", [](Widget &w, uint32_t id) { check(mv_tree_view_scroll_to(w.get(), id), "scroll_to_node"); })
        // MenuBar and Menu
        .def("add_menu", [](Widget &w, const std::string &title) {
            mv_widget *menu = nullptr;
            check(mv_menu_bar_add_menu(w.get(), title.c_str(), &menu), "add_menu");
            return w.wrap(menu);
        })
        .def("add_menu_item", [](Widget &w, const std::string &t, uint32_t k, uint32_t mods, uint32_t flags) {
            uint32_t index = 0;
            check(mv_menu_add_item(w.get(), t.c_str(), k, mods, flags, &index), "add_menu_item");
            return index;
        }, nb::arg("text"), nb::arg("key") = 0, nb::arg("mods") = 0, nb::arg("flags") = 0)
        .def("add_separator", [](Widget &w) {
            uint32_t index = 0;
            check(mv_menu_add_separator(w.get(), &index), "add_separator");
            return index;
        })
        .def("set_item_enabled", [](Widget &w, uint32_t i, bool e) {
            check(mv_menu_set_item_enabled(w.get(), i, e), "set_item_enabled");
        })
        .def("set_item_checked", [](Widget &w, uint32_t i, bool c) {
            check(mv_menu_set_item_checked(w.get(), i, c), "set_item_checked");
        })
        .def("is_item_checked", [](Widget &w, uint32_t i) { return mv_menu_is_item_checked(w.get(), i); })
        // Splitter
        .def("set_vertical", [](Widget &w, bool v) { check(mv_splitter_set_vertical(w.get(), v), "set_vertical"); })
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
            mv_widget *p = w.get();
            check(mv_image_set_pixels(p, width, height, stride, px, premul), "set_pixels");
        }, nb::arg("data"), nb::arg("width"), nb::arg("height"), nb::arg("stride") = 0, nb::arg("premultiplied") = false,
           "RGBA8 pixels (straight alpha unless premultiplied).")
        .def("set_fit", [](Widget &w, uint32_t f) { check(mv_image_set_fit(w.get(), f), "set_fit"); })
        // Table
        .def("add_column", [](Widget &w, const std::string &t, float width) {
            check(mv_table_add_column(w.get(), t.c_str(), width), "add_column");
        }, nb::arg("title"), nb::arg("width") = 0.0f)
        .def_prop_ro("column_count", [](Widget &w) { return mv_table_column_count(w.get()); })
        .def("set_table_source", [](Widget &w, size_t rows, nb::object fn) {
            Callback *cb = w.app()->keep(std::move(fn), w.get(), SLOT_SOURCE);
            check(mv_table_set_source(w.get(), rows, table_trampoline, cb), "set_table_source");
        }, nb::arg("rows"), nb::arg("text_fn"), "Cells come from `text_fn(row, column) -> str` (only rows on screen).")
        .def("table_scroll_to", [](Widget &w, size_t row) { check(mv_table_scroll_to(w.get(), row), "table_scroll_to"); })
        .def_prop_ro("current_column", [](Widget &w) { return mv_table_current_column(w.get()); })
        // DatePicker
        .def_prop_rw("date",
                     [](Widget &w) {
                         int32_t y = 0;
                         uint32_t mo = 0;
                         uint32_t d = 0;
                         check(mv_date_picker_get_date(w.get(), &y, &mo, &d), "get_date");
                         return std::make_tuple(y, mo, d);
                     },
                     [](Widget &w, std::tuple<int32_t, uint32_t, uint32_t> v) {
                         check(mv_date_picker_set_date(w.get(), std::get<0>(v), std::get<1>(v), std::get<2>(v)),
                               "set_date");
                     })
        // ColorPicker
        .def_prop_rw("color",
                     [](Widget &w) {
                         mv_color c{};
                         check(mv_color_picker_get_color(w.get(), &c), "get_color");
                         return std::make_tuple(c.r, c.g, c.b);
                     },
                     [](Widget &w, std::tuple<float, float, float> v) {
                         check(mv_color_picker_set_color(w.get(), mv_color{std::get<0>(v), std::get<1>(v), std::get<2>(v), 1.0f}),
                               "set_color");
                     });

    // ---- Phase 6 ----
    register_phase6(m, app_cls, win_cls, widget_cls);
}
