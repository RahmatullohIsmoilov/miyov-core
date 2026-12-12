// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// nanobind module `vexel._vexel`. Rule: every call into the engine that can
// block, lay out or render runs under nb::gil_scoped_release so Python
// threads keep running. Event callbacks re-acquire the GIL before touching
// Python objects.

#include <nanobind/nanobind.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/tuple.h>

#include <vexel/vexel.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>

namespace nb = nanobind;

namespace {

void check(vx_result r, const char *what) {
    if (VX_FAILED(r)) {
        throw std::runtime_error(std::string(what) + ": " + vx_result_string(r));
    }
}

struct Event {
    uint32_t type = VX_EVENT_NONE;
    int32_t width = 0;
    int32_t height = 0;
    std::tuple<int32_t, int32_t, int32_t, int32_t> damage{0, 0, 0, 0};

    explicit Event(const vx_event &ev) : type(ev.type) {
        if (ev.type == VX_EVENT_RESIZE) {
            width = ev.data.resize.width;
            height = ev.data.resize.height;
        } else if (ev.type == VX_EVENT_PAINT) {
            const vx_irect &d = ev.data.paint.damage;
            damage = {d.x, d.y, d.width, d.height};
        }
    }
};

struct WindowDeleter {
    void operator()(vx_window *w) const { vx_window_destroy(w); }
};

class Window {
public:
    Window(const std::string &title, int32_t width, int32_t height, bool borderless,
           uint32_t chrome) {
        vx_window_desc d{};
        d.struct_size = sizeof(d);
        d.title = title.c_str();
        d.width = width;
        d.height = height;
        d.flags = static_cast<uint32_t>(VX_WINDOW_RESIZABLE) |
                  (borderless ? static_cast<uint32_t>(VX_WINDOW_BORDERLESS) : 0U);
        d.chrome = chrome;
        vx_window *raw = nullptr;
        check(vx_window_create(&d, &raw), "vx_window_create");
        window_.reset(raw);
        check(vx_window_set_event_callback(raw, &Window::trampoline, this),
              "vx_window_set_event_callback");
    }

    void set_on_event(nb::object callback) { callback_ = std::move(callback); }

    void invalidate(std::optional<std::tuple<float, float, float, float>> rect) {
        if (rect) {
            const auto [x, y, w, h] = *rect;
            const vx_rect r{x, y, w, h};
            check(vx_window_invalidate_rect(window_.get(), &r), "vx_window_invalidate_rect");
        } else {
            check(vx_window_invalidate_rect(window_.get(), nullptr), "vx_window_invalidate_rect");
        }
    }

    void request_close() { check(vx_window_request_close(window_.get()), "vx_window_request_close"); }
    bool is_closed() const { return vx_window_is_closed(window_.get()); }

    std::tuple<int32_t, int32_t> size() const {
        int32_t w = 0;
        int32_t h = 0;
        vx_window_get_size(window_.get(), &w, &h);
        return {w, h};
    }

private:
    static bool trampoline(const vx_event *ev, void *userdata) {
        auto *self = static_cast<Window *>(userdata);
        nb::gil_scoped_acquire gil;
        if (!self->callback_.is_valid() || self->callback_.is_none()) {
            return false;
        }
        try {
            self->callback_(Event(*ev));
        } catch (nb::python_error &e) {
            // Exceptions must not unwind through the C ABI.
            e.discard_as_unraisable("vexel event callback");
        }
        return true;
    }

    std::unique_ptr<vx_window, WindowDeleter> window_;
    nb::object callback_;
};

struct AppDeleter {
    void operator()(vx_app *a) const { vx_app_destroy(a); }
};

class App {
public:
    App(const std::string &name, uint32_t chrome) {
        vx_app_desc d{};
        d.struct_size = sizeof(d);
        d.name = name.c_str();
        d.chrome = chrome;
        vx_app *raw = nullptr;
        check(vx_app_create(&d, &raw), "vx_app_create");
        app_.reset(raw);
    }

    int32_t run() {
        nb::gil_scoped_release release;
        return vx_app_run(app_.get());
    }

    void quit(int32_t code) { vx_app_quit(app_.get(), code); }

private:
    std::unique_ptr<vx_app, AppDeleter> app_;
};

bool poll_events() {
    nb::gil_scoped_release release;
    return vx_poll_events();
}

bool wait_events(std::optional<uint32_t> timeout_ms) {
    nb::gil_scoped_release release;
    return vx_wait_events(timeout_ms.value_or(VX_WAIT_FOREVER));
}

} // namespace

NB_MODULE(_vexel, m) {
    m.doc() = "VexelUI native module (use `vexel` or `vexel.core`)";

    m.def("api_version", &vx_api_version);
    m.def("api_version_string", &vx_api_version_string);
    m.def("poll_events", &poll_events,
          "Dispatch pending events without blocking. False when no windows remain.");
    m.def("wait_events", &wait_events, nb::arg("timeout_ms") = nb::none(),
          "Block (GIL released) until an event arrives or the timeout passes.");
    m.def("wake_event_loop", &vx_wake_event_loop);

    m.attr("CHROME_NATIVE") = static_cast<uint32_t>(VX_CHROME_NATIVE);
    m.attr("CHROME_NONE") = static_cast<uint32_t>(VX_CHROME_NONE);
    m.attr("CHROME_MACOS") = static_cast<uint32_t>(VX_CHROME_MACOS);
    m.attr("CHROME_WIN11") = static_cast<uint32_t>(VX_CHROME_WIN11);
    m.attr("CHROME_LINUX") = static_cast<uint32_t>(VX_CHROME_LINUX);
    m.attr("EVENT_CLOSE_REQUESTED") = static_cast<uint32_t>(VX_EVENT_CLOSE_REQUESTED);
    m.attr("EVENT_RESIZE") = static_cast<uint32_t>(VX_EVENT_RESIZE);
    m.attr("EVENT_PAINT") = static_cast<uint32_t>(VX_EVENT_PAINT);

    nb::class_<Event>(m, "Event")
        .def_ro("type", &Event::type)
        .def_ro("width", &Event::width)
        .def_ro("height", &Event::height)
        .def_ro("damage", &Event::damage);

    nb::class_<Window>(m, "Window")
        .def(nb::init<const std::string &, int32_t, int32_t, bool, uint32_t>(),
             nb::arg("title") = "VexelUI", nb::arg("width") = 800, nb::arg("height") = 600,
             nb::arg("borderless") = true,
             nb::arg("chrome") = static_cast<uint32_t>(VX_CHROME_NATIVE))
        .def("set_on_event", &Window::set_on_event, nb::arg("callback").none())
        .def("invalidate", &Window::invalidate, nb::arg("rect") = nb::none())
        .def("request_close", &Window::request_close)
        .def_prop_ro("is_closed", &Window::is_closed)
        .def_prop_ro("size", &Window::size);

    nb::class_<App>(m, "App")
        .def(nb::init<const std::string &, uint32_t>(), nb::arg("name") = "vexel",
             nb::arg("chrome") = static_cast<uint32_t>(VX_CHROME_NATIVE))
        .def("run", &App::run, "Run the framework loop with the GIL released.")
        .def("quit", &App::quit, nb::arg("exit_code") = 0);
}
