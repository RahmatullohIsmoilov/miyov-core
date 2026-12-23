// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// `miyov.core` (Library mode, Layer 1) for Python: the caller-owned loop,
// bare windows with drag and drop and owners, and the desktop services of
// miyov/desktop.h (native dialogs, tray icons, notifications).
//
//   import miyov.core as mvc
//   win = mvc.Window("Drop files here", 480, 320)
//   win.set_drop_target(mvc.DragFormat.FILES)
//   win.on_event(lambda e: e["type"] == mvc.Event.DROP and print(win.drop_files()))
//   mvc.file_dialog(lambda r: print(r["paths"]), title="Open")
//   while mvc.wait_events():
//       pass
//
// Built strictly on the public C11 headers. Every call that waits for or
// dispatches events (poll_events, wait_events, start_drag, which runs the
// OS drag loop on Windows) releases the GIL; callbacks take it back. An
// exception raised in a callback is re-raised from the poll_events /
// wait_events call that ran it.

#include <nanobind/nanobind.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/tuple.h>
#include <nanobind/stl/vector.h>

#include <miyov/desktop.h>
#include <miyov/testing.h>
#include <miyov/print.h>
#include <miyov/window.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nb = nanobind;

namespace miyov_py {

void check_result(mv_result r, const char *what);

namespace {

// ---- errors from callbacks ------------------------------------------------------------

// The first exception raised by a callback since the last poll; re-raised
// from poll_events / wait_events (GIL held while touched).
std::unique_ptr<nb::python_error> &pending_error() {
    static std::unique_ptr<nb::python_error> *e = new std::unique_ptr<nb::python_error>(); // never destroyed:
    return *e; // it may hold Python objects, which must not be freed after the interpreter is gone
}

void raise_pending() {
    if (pending_error()) {
        std::unique_ptr<nb::python_error> e = std::move(pending_error());
        throw nb::python_error(std::move(*e));
    }
}

// Call `fn` with the GIL taken; keep the first exception for later.
template <typename F> void guarded(F &&fn) {
    nb::gil_scoped_acquire acquire;
    try {
        fn();
    } catch (nb::python_error &e) {
        if (!pending_error()) {
            pending_error() = std::make_unique<nb::python_error>(std::move(e));
        }
    } catch (const std::exception &e) {
        if (!pending_error()) {
            PyErr_SetString(PyExc_RuntimeError, e.what());
            pending_error() = std::make_unique<nb::python_error>();
        }
    }
}

// A reference to a Python callable that outlives the call that took it
// (one-shot dialog callbacks, notifications, loop tasks). Released with the
// GIL held, never at process exit.
struct HeldCallable {
    PyObject *fn = nullptr;
    explicit HeldCallable(nb::handle h) : fn(h.ptr()) { Py_XINCREF(fn); }
    ~HeldCallable() {
        if (fn != nullptr && Py_IsInitialized() != 0) {
            nb::gil_scoped_acquire acquire;
            Py_DECREF(fn);
        }
    }
    HeldCallable(const HeldCallable &) = delete;
    HeldCallable &operator=(const HeldCallable &) = delete;
    nb::handle get() const { return nb::handle(fn); }
};

std::vector<std::string> list_or_empty(const std::optional<std::vector<std::string>> &v) {
    return v ? *v : std::vector<std::string>();
}

// ---- the loop ---------------------------------------------------------------------------------

bool poll_events() {
    bool open = false;
    {
        nb::gil_scoped_release release;
        open = mv_poll_events();
    }
    raise_pending();
    return open;
}

bool wait_events(uint32_t timeout_ms) {
    bool open = false;
    {
        nb::gil_scoped_release release;
        open = mv_wait_events(timeout_ms);
    }
    raise_pending();
    return open;
}

void loop_task(void *userdata) {
    std::unique_ptr<HeldCallable> held(static_cast<HeldCallable *>(userdata));
    guarded([&] { held->get()(); });
}

// Thread-safe: run `fn()` on the UI thread from the next poll / wait.
void loop_post(nb::object fn) {
    if (!PyCallable_Check(fn.ptr())) {
        throw nb::type_error("loop_post: fn must be callable");
    }
    auto held = std::make_unique<HeldCallable>(fn);
    check_result(mv_loop_post(loop_task, held.get()), "mv_loop_post");
    held.release(); // loop_task owns it now
}

// ---- events as dicts ----------------------------------------------------------------------------

nb::dict event_dict(const mv_event &e) {
    nb::dict d;
    d["type"] = e.type;
    switch (e.type) {
    case MV_EVENT_RESIZE:
        d["width"] = e.data.resize.width;
        d["height"] = e.data.resize.height;
        break;
    case MV_EVENT_MOUSE_MOVE:
    case MV_EVENT_MOUSE_BUTTON:
        d["x"] = e.data.mouse.position.x;
        d["y"] = e.data.mouse.position.y;
        d["button"] = e.data.mouse.button;
        d["pressed"] = e.data.mouse.pressed;
        d["modifiers"] = e.data.mouse.modifiers;
        break;
    case MV_EVENT_KEY:
        d["keycode"] = e.data.key.keycode;
        d["pressed"] = e.data.key.pressed;
        d["modifiers"] = e.data.key.modifiers;
        break;
    case MV_EVENT_TEXT_INPUT:
        d["text"] = std::string(e.data.text.utf8);
        break;
    case MV_EVENT_DRAG_ENTER:
    case MV_EVENT_DRAG_OVER:
    case MV_EVENT_DRAG_LEAVE:
    case MV_EVENT_DROP:
    case MV_EVENT_DRAG_FINISHED:
        d["x"] = e.data.drag.position.x;
        d["y"] = e.data.drag.position.y;
        d["formats"] = e.data.drag.formats;
        d["actions"] = e.data.drag.actions;
        d["action"] = e.data.drag.action;
        d["modifiers"] = e.data.drag.modifiers;
        d["from_self"] = e.data.drag.from_self;
        break;
    default:
        break;
    }
    return d;
}

// Strings kept alive for a mv_drag_data.
struct DragStrings {
    std::optional<std::string> text;
    std::vector<std::string> files;
    std::vector<const char *> ptrs;
    mv_drag_data data{};

    DragStrings(std::optional<std::string> t, std::vector<std::string> f) : text(std::move(t)), files(std::move(f)) {
        for (const std::string &s : files) {
            ptrs.push_back(s.c_str());
        }
        data.struct_size = sizeof(data);
        data.text = text ? text->c_str() : nullptr;
        data.text_length = text ? text->size() : 0;
        data.files = ptrs.empty() ? nullptr : ptrs.data();
        data.file_count = static_cast<uint32_t>(ptrs.size());
    }
};

// ---- Window -------------------------------------------------------------------------------------

class CoreWindow {
  public:
    CoreWindow(const std::string &title, int32_t width, int32_t height, uint32_t flags, CoreWindow *owner) {
        mv_window_desc d{};
        d.struct_size = sizeof(d);
        d.title = title.c_str();
        d.width = width;
        d.height = height;
        d.flags = flags;
        d.owner = owner != nullptr ? owner->get() : nullptr;
        mv_result r = MV_OK;
        {
            nb::gil_scoped_release release;
            r = mv_window_create(&d, &w_);
        }
        check_result(r, "mv_window_create");
        mv_window_set_event_callback(w_, &CoreWindow::trampoline, this);
    }
    ~CoreWindow() { destroy(); }
    CoreWindow(const CoreWindow &) = delete;
    CoreWindow &operator=(const CoreWindow &) = delete;

    mv_window *get() const {
        if (w_ == nullptr) {
            throw std::runtime_error("this window was destroyed");
        }
        return w_;
    }
    void destroy() {
        if (w_ != nullptr) {
            mv_window_destroy(w_);
            w_ = nullptr;
        }
        callback_ = nb::object();
    }
    bool alive() const { return w_ != nullptr; }
    void on_event(nb::object fn) {
        if (!fn.is_none() && !PyCallable_Check(fn.ptr())) {
            throw nb::type_error("on_event: callback must be callable or None");
        }
        callback_ = std::move(fn);
    }
    int traverse(visitproc visit, void *arg) const {
        Py_VISIT(callback_.ptr());
        return 0;
    }
    void clear() { callback_ = nb::object(); }

    void set_owner(std::optional<CoreWindow *> owner) {
        check_result(mv_window_set_owner(get(), owner && *owner != nullptr ? (*owner)->get() : nullptr),
                     "mv_window_set_owner");
    }
    uintptr_t owner_id() const { return reinterpret_cast<uintptr_t>(mv_window_get_owner(get())); }
    uintptr_t id() const { return reinterpret_cast<uintptr_t>(w_); }

    void start_drag(std::optional<std::string> text, std::optional<std::vector<std::string>> files,
                    uint32_t actions) {
        DragStrings s(std::move(text), list_or_empty(files));
        mv_window *w = get();
        mv_result r = MV_OK;
        {
            nb::gil_scoped_release release; // Windows: the OS drag loop runs here
            r = mv_window_start_drag(w, &s.data, actions);
        }
        raise_pending();
        check_result(r, "mv_window_start_drag");
    }
    void simulate_drop(uint32_t type, float x, float y, std::optional<std::string> text,
                       std::optional<std::vector<std::string>> files, uint32_t actions) {
        const bool has_data = text.has_value() || files.has_value();
        DragStrings s(std::move(text), list_or_empty(files));
        check_result(mv_window_simulate_drop(get(), type, mv_point{x, y}, has_data ? &s.data : nullptr, actions),
                     "mv_window_simulate_drop");
    }
    std::string drop_text() const {
        const size_t n = mv_drag_get_text(get(), nullptr, 0);
        std::string out(n + 1, '\0');
        mv_drag_get_text(get(), out.data(), out.size());
        out.resize(n);
        return out;
    }
    std::vector<std::string> drop_files() const {
        std::vector<std::string> out;
        for (uint32_t i = 0; i < mv_drag_get_file_count(get()); ++i) {
            const size_t n = mv_drag_get_file(get(), i, nullptr, 0);
            std::string s(n + 1, '\0');
            mv_drag_get_file(get(), i, s.data(), s.size());
            s.resize(n);
            out.push_back(std::move(s));
        }
        return out;
    }

  private:
    static bool trampoline(const mv_event *ev, void *userdata) {
        auto *self = static_cast<CoreWindow *>(userdata);
        guarded([&] {
            if (self->callback_.is_valid() && !self->callback_.is_none()) {
                self->callback_(event_dict(*ev));
            }
        });
        return true;
    }

    mv_window *w_ = nullptr;
    nb::object callback_;
};

// ---- dialogs ---------------------------------------------------------------------------------------

void dialog_trampoline(const mv_dialog_result *r, void *userdata) {
    std::unique_ptr<HeldCallable> held(static_cast<HeldCallable *>(userdata));
    guarded([&] {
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
        held->get()(d);
    });
}

void file_dialog(nb::object callback, uint32_t kind, std::optional<std::string> title,
                 std::optional<std::string> folder, std::optional<std::string> file_name,
                 std::optional<std::vector<std::pair<std::string, std::string>>> filters, uint32_t filter_index,
                 bool multiple, std::optional<CoreWindow *> parent, std::optional<std::string> accept_label) {
    if (!PyCallable_Check(callback.ptr())) {
        throw nb::type_error("file_dialog: callback must be callable");
    }
    std::vector<mv_file_filter> f;
    if (filters) {
        for (const auto &p : *filters) {
            f.push_back(mv_file_filter{p.first.c_str(), p.second.c_str()});
        }
    }
    mv_file_dialog_desc d{};
    d.struct_size = sizeof(d);
    d.kind = kind;
    d.flags = multiple ? static_cast<uint32_t>(MV_FILE_DIALOG_MULTIPLE) : 0U;
    d.parent = parent && *parent != nullptr ? (*parent)->get() : nullptr;
    d.title = title ? title->c_str() : nullptr;
    d.accept_label = accept_label ? accept_label->c_str() : nullptr;
    d.folder = folder ? folder->c_str() : nullptr;
    d.file_name = file_name ? file_name->c_str() : nullptr;
    d.filters = f.empty() ? nullptr : f.data();
    d.filter_count = static_cast<uint32_t>(f.size());
    d.filter_index = filter_index;
    auto held = std::make_unique<HeldCallable>(callback);
    check_result(mv_file_dialog_show(&d, dialog_trampoline, held.get()), "mv_file_dialog_show");
    held.release(); // runs exactly once
}

void message_box(nb::object callback, const std::string &message, std::optional<std::string> title,
                 std::optional<std::string> detail, uint32_t icon, uint32_t buttons, uint32_t default_button,
                 std::optional<CoreWindow *> parent) {
    if (!PyCallable_Check(callback.ptr())) {
        throw nb::type_error("message_box: callback must be callable");
    }
    mv_message_box_desc d{};
    d.struct_size = sizeof(d);
    d.parent = parent && *parent != nullptr ? (*parent)->get() : nullptr;
    d.title = title ? title->c_str() : nullptr;
    d.message = message.c_str();
    d.detail = detail ? detail->c_str() : nullptr;
    d.icon = icon;
    d.buttons = buttons;
    d.default_button = default_button;
    auto held = std::make_unique<HeldCallable>(callback);
    check_result(mv_message_box_show(&d, dialog_trampoline, held.get()), "mv_message_box_show");
    held.release();
}

// ---- icons ------------------------------------------------------------------------------------------

mv_icon_image icon_of(const nb::bytes &rgba, int32_t width, int32_t height) {
    if (width <= 0 || height <= 0 || rgba.size() < static_cast<size_t>(width) * static_cast<size_t>(height) * 4U) {
        throw nb::value_error("icon: need width * height * 4 bytes of RGBA8");
    }
    return mv_icon_image{width, height, width * 4, reinterpret_cast<const uint8_t *>(rgba.c_str())};
}

// ---- tray ---------------------------------------------------------------------------------------------

class Tray {
  public:
    Tray(nb::bytes icon, int32_t width, int32_t height, const std::string &tooltip, nb::object callback)
        : callback_(std::move(callback)) {
        if (!callback_.is_none() && !PyCallable_Check(callback_.ptr())) {
            throw nb::type_error("Tray: callback must be callable or None");
        }
        mv_tray_desc d{};
        d.struct_size = sizeof(d);
        d.tooltip = tooltip.c_str();
        d.icon = icon_of(icon, width, height);
        d.callback = &Tray::trampoline;
        d.userdata = this;
        check_result(mv_tray_create(&d, &tray_), "mv_tray_create");
    }
    ~Tray() { destroy(); }
    Tray(const Tray &) = delete;
    Tray &operator=(const Tray &) = delete;

    mv_tray *get() const {
        if (tray_ == nullptr) {
            throw std::runtime_error("this tray icon was destroyed");
        }
        return tray_;
    }
    void destroy() {
        if (tray_ != nullptr) {
            mv_tray_destroy(tray_);
            tray_ = nullptr;
        }
    }
    int traverse(visitproc visit, void *arg) const {
        Py_VISIT(callback_.ptr());
        return 0;
    }
    void clear() { callback_ = nb::none(); }

    // items: [(id, parent_id, label, flags), ...]
    void set_menu(const std::vector<std::tuple<uint32_t, uint32_t, std::optional<std::string>, uint32_t>> &items) {
        std::vector<std::string> labels;
        labels.reserve(items.size());
        std::vector<mv_tray_menu_item> c;
        for (const auto &it : items) {
            labels.push_back(std::get<2>(it).value_or(""));
        }
        for (size_t i = 0; i < items.size(); ++i) {
            c.push_back(mv_tray_menu_item{std::get<0>(items[i]), std::get<1>(items[i]),
                                          std::get<2>(items[i]) ? labels[i].c_str() : nullptr,
                                          std::get<3>(items[i])});
        }
        check_result(mv_tray_set_menu(get(), c.empty() ? nullptr : c.data(), static_cast<uint32_t>(c.size())),
                     "mv_tray_set_menu");
    }

  private:
    static void trampoline(const mv_tray_event *ev, void *userdata) {
        auto *self = static_cast<Tray *>(userdata);
        guarded([&] {
            if (self->callback_.is_valid() && !self->callback_.is_none()) {
                nb::dict d;
                d["type"] = ev->type;
                d["item_id"] = ev->item_id;
                d["x"] = ev->x;
                d["y"] = ev->y;
                self->callback_(d);
            }
        });
    }

    mv_tray *tray_ = nullptr;
    nb::object callback_;
};

// ---- notifications ----------------------------------------------------------------------------------

struct NotificationCall {
    std::unique_ptr<HeldCallable> fn;
};

void notification_trampoline(const mv_notification_event *ev, void *userdata) {
    auto *call = static_cast<NotificationCall *>(userdata);
    const bool last = ev->type == MV_NOTIFICATION_EVENT_DISMISSED || ev->type == MV_NOTIFICATION_EVENT_FAILED;
    guarded([&] {
        if (call->fn) {
            nb::dict d;
            d["type"] = ev->type;
            d["id"] = ev->id;
            d["action_index"] = ev->action_index;
            call->fn->get()(d);
        }
    });
    if (last) {
        delete call; // no events after DISMISSED or FAILED
    }
}

uint32_t notify(const std::string &title, std::optional<std::string> body,
                std::optional<std::vector<std::string>> actions, uint32_t urgency, nb::object callback,
                std::optional<nb::bytes> icon, int32_t icon_width, int32_t icon_height) {
    if (!callback.is_none() && !PyCallable_Check(callback.ptr())) {
        throw nb::type_error("notify: callback must be callable or None");
    }
    const std::vector<std::string> acts = list_or_empty(actions);
    std::vector<const char *> ptrs;
    for (const std::string &a : acts) {
        ptrs.push_back(a.c_str());
    }
    mv_notification_desc d{};
    d.struct_size = sizeof(d);
    d.title = title.c_str();
    d.body = body ? body->c_str() : nullptr;
    if (icon) {
        d.icon = icon_of(*icon, icon_width, icon_height);
    }
    d.actions = ptrs.empty() ? nullptr : ptrs.data();
    d.action_count = static_cast<uint32_t>(ptrs.size());
    d.urgency = urgency;
    auto call = std::make_unique<NotificationCall>();
    if (!callback.is_none()) {
        call->fn = std::make_unique<HeldCallable>(callback);
    }
    d.callback = notification_trampoline;
    d.userdata = call.get();
    uint32_t id = 0;
    check_result(mv_notification_show(&d, &id), "mv_notification_show");
    call.release(); // freed after its last event
    return id;
}

template <typename T> PyType_Slot *core_gc_slots() {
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

void set_constants(nb::module_ &m, const char *name, const char *doc,
                   std::initializer_list<std::pair<const char *, uint32_t>> values) {
    nb::module_ sub = m.def_submodule(name, doc);
    for (const auto &v : values) {
        sub.attr(v.first) = v.second;
    }
}

#include "core_phase6.inc"

} // namespace

void register_core(nb::module_ &m) {
    m.doc() = "MiyovUI Library mode (Layer 1): caller-owned loop, windows, drag and drop, dialogs, tray, "
              "notifications.";
    set_constants(m, "Event", "Window event types (enum mv_event_type).",
                  {{"CLOSE_REQUESTED", MV_EVENT_CLOSE_REQUESTED},
                   {"RESIZE", MV_EVENT_RESIZE},
                   {"PAINT", MV_EVENT_PAINT},
                   {"MOUSE_MOVE", MV_EVENT_MOUSE_MOVE},
                   {"MOUSE_BUTTON", MV_EVENT_MOUSE_BUTTON},
                   {"KEY", MV_EVENT_KEY},
                   {"TEXT_INPUT", MV_EVENT_TEXT_INPUT},
                   {"DRAG_ENTER", MV_EVENT_DRAG_ENTER},
                   {"DRAG_OVER", MV_EVENT_DRAG_OVER},
                   {"DRAG_LEAVE", MV_EVENT_DRAG_LEAVE},
                   {"DROP", MV_EVENT_DROP},
                   {"DRAG_FINISHED", MV_EVENT_DRAG_FINISHED}});
    set_constants(m, "DragFormat", "What dragged data holds (enum mv_drag_format).",
                  {{"TEXT", MV_DRAG_FORMAT_TEXT}, {"FILES", MV_DRAG_FORMAT_FILES}});
    set_constants(m, "DragAction", "Drag and drop actions (enum mv_drag_action).",
                  {{"NONE", MV_DRAG_ACTION_NONE},
                   {"COPY", MV_DRAG_ACTION_COPY},
                   {"MOVE", MV_DRAG_ACTION_MOVE},
                   {"LINK", MV_DRAG_ACTION_LINK}});
    set_constants(m, "FileDialog", "File dialog kinds (enum mv_file_dialog_kind).",
                  {{"OPEN", MV_FILE_DIALOG_OPEN}, {"SAVE", MV_FILE_DIALOG_SAVE}, {"FOLDER", MV_FILE_DIALOG_FOLDER}});
    set_constants(m, "MessageIcon", "Message box icons.",
                  {{"INFO", MV_MESSAGE_INFO},
                   {"WARNING", MV_MESSAGE_WARNING},
                   {"ERROR", MV_MESSAGE_ERROR},
                   {"QUESTION", MV_MESSAGE_QUESTION}});
    set_constants(m, "MessageButtons", "Message box button sets.",
                  {{"OK", MV_MESSAGE_BUTTONS_OK},
                   {"OK_CANCEL", MV_MESSAGE_BUTTONS_OK_CANCEL},
                   {"YES_NO", MV_MESSAGE_BUTTONS_YES_NO},
                   {"YES_NO_CANCEL", MV_MESSAGE_BUTTONS_YES_NO_CANCEL}});
    set_constants(m, "MessageButton", "The button that closed a message box.",
                  {{"NONE", MV_MESSAGE_BUTTON_NONE},
                   {"OK", MV_MESSAGE_BUTTON_OK},
                   {"CANCEL", MV_MESSAGE_BUTTON_CANCEL},
                   {"YES", MV_MESSAGE_BUTTON_YES},
                   {"NO", MV_MESSAGE_BUTTON_NO}});
    set_constants(m, "Result", "Result codes (mv_result) seen in dialog results.",
                  {{"OK", static_cast<uint32_t>(MV_OK)}});
    m.attr("Result").attr("CANCELLED") = static_cast<int32_t>(MV_ERROR_CANCELLED);
    m.attr("Result").attr("UNSUPPORTED") = static_cast<int32_t>(MV_ERROR_UNSUPPORTED);
    set_constants(m, "TrayEvent", "Tray icon events (enum mv_tray_event_type).",
                  {{"ACTIVATE", MV_TRAY_EVENT_ACTIVATE},
                   {"SECONDARY", MV_TRAY_EVENT_SECONDARY},
                   {"MENU_ITEM", MV_TRAY_EVENT_MENU_ITEM},
                   {"STATUS", MV_TRAY_EVENT_STATUS}});
    set_constants(m, "TrayStatus", "Tray icon status (enum mv_tray_status).",
                  {{"PENDING", MV_TRAY_STATUS_PENDING},
                   {"VISIBLE", MV_TRAY_STATUS_VISIBLE},
                   {"UNAVAILABLE", MV_TRAY_STATUS_UNAVAILABLE}});
    set_constants(m, "TrayItem", "Tray menu item flags (enum mv_tray_item_flags).",
                  {{"DISABLED", MV_TRAY_ITEM_DISABLED},
                   {"CHECKABLE", MV_TRAY_ITEM_CHECKABLE},
                   {"CHECKED", MV_TRAY_ITEM_CHECKED},
                   {"SEPARATOR", MV_TRAY_ITEM_SEPARATOR}});
    set_constants(m, "Notification", "Notification events (enum mv_notification_event_type).",
                  {{"ACTIVATED", MV_NOTIFICATION_EVENT_ACTIVATED},
                   {"ACTION", MV_NOTIFICATION_EVENT_ACTION},
                   {"DISMISSED", MV_NOTIFICATION_EVENT_DISMISSED},
                   {"FAILED", MV_NOTIFICATION_EVENT_FAILED}});
    set_constants(m, "Urgency", "Notification urgency.",
                  {{"LOW", MV_NOTIFICATION_LOW}, {"NORMAL", MV_NOTIFICATION_NORMAL}, {"CRITICAL", MV_NOTIFICATION_CRITICAL}});
    set_constants(m, "WindowFlag", "Window flags (enum mv_window_flags).",
                  {{"RESIZABLE", MV_WINDOW_RESIZABLE}, {"HIDDEN", MV_WINDOW_HIDDEN}});

    m.def("backend_name", [] { return std::string(mv_window_backend_name()); });
    m.def("poll_events", &poll_events, "Dispatch pending events without waiting (GIL released).");
    m.def("wait_events", &wait_events, nb::arg("timeout_ms") = UINT32_MAX,
          "Wait for events and dispatch them (GIL released). False when nothing keeps the loop alive.");
    m.def("wake", [] { mv_wake_event_loop(); }, "Wake wait_events from another thread.");
    m.def("loop_post", &loop_post, nb::arg("fn"), "Thread-safe: run fn() on the UI thread soon.");
    m.def("loop_retain", [] { mv_loop_retain(); }, "Keep wait_events running with no window open.");
    m.def("loop_release", [] { mv_loop_release(); });
    m.def("open_window_count", [] { return mv_window_open_count(); });

    nb::class_<CoreWindow>(m, "Window", "A Layer 1 window (mv_window): events, drag and drop, owner.",
                           nb::type_slots(core_gc_slots<CoreWindow>()))
        .def("__init__",
             [](CoreWindow *self, const std::string &title, int32_t width, int32_t height, uint32_t flags,
                std::optional<CoreWindow *> owner) {
                 new (self) CoreWindow(title, width, height, flags, owner ? *owner : nullptr);
             },
             nb::arg("title") = "", nb::arg("width") = 640, nb::arg("height") = 480,
             nb::arg("flags") = static_cast<uint32_t>(MV_WINDOW_RESIZABLE), nb::arg("owner") = nb::none())
        .def("destroy", &CoreWindow::destroy)
        .def_prop_ro("alive", &CoreWindow::alive)
        .def("on_event", &CoreWindow::on_event, nb::arg("callback").none(),
             "callback(event: dict) for every event (type, and its fields).")
        .def("set_owner", &CoreWindow::set_owner, nb::arg("owner").none())
        .def("is_owned_by", [](const CoreWindow &w, const CoreWindow &o) { return w.owner_id() == o.id(); })
        .def_prop_ro("has_owner", [](const CoreWindow &w) { return w.owner_id() != 0U; })
        .def("request_close", [](CoreWindow &w) { check_result(mv_window_request_close(w.get()), "request_close"); })
        .def("set_drop_target", [](CoreWindow &w, uint32_t formats) {
            check_result(mv_window_set_drop_target(w.get(), formats), "mv_window_set_drop_target");
        }, nb::arg("formats"))
        .def("set_drop_action", [](CoreWindow &w, uint32_t action) {
            check_result(mv_window_set_drop_action(w.get(), action), "mv_window_set_drop_action");
        }, nb::arg("action"), "Answer DRAG_ENTER / DRAG_OVER: the action a drop would do.")
        .def("start_drag", &CoreWindow::start_drag, nb::arg("text") = nb::none(), nb::arg("files") = nb::none(),
             nb::arg("actions") = static_cast<uint32_t>(MV_DRAG_ACTION_COPY),
             "Drag text and/or files out of this window (during a button press).")
        .def("simulate_drop", &CoreWindow::simulate_drop, nb::arg("type"), nb::arg("x"), nb::arg("y"),
             nb::arg("text") = nb::none(), nb::arg("files") = nb::none(), nb::arg("actions") = 0U,
             "Tests: deliver a drag event as the OS would.")
        .def("drop_text", &CoreWindow::drop_text, "Text of the latest drop.")
        .def("drop_files", &CoreWindow::drop_files, "Files of the latest drop.");

    m.def("set_app_info", [](const std::string &id, const std::string &name) {
        check_result(mv_desktop_set_app_info(id.c_str(), name.c_str()), "mv_desktop_set_app_info");
    }, nb::arg("app_id"), nb::arg("display_name"));
    m.def("file_dialog", &file_dialog, nb::arg("callback"), nb::arg("kind") = static_cast<uint32_t>(MV_FILE_DIALOG_OPEN),
          nb::arg("title") = nb::none(), nb::arg("folder") = nb::none(), nb::arg("file_name") = nb::none(),
          nb::arg("filters") = nb::none(), nb::arg("filter_index") = 0U, nb::arg("multiple") = false,
          nb::arg("parent") = nb::none(), nb::arg("accept_label") = nb::none(),
          "Native file/save/folder dialog; callback(result: dict) runs once on the UI thread.");
    m.def("message_box", &message_box, nb::arg("callback"), nb::arg("message"), nb::arg("title") = nb::none(),
          nb::arg("detail") = nb::none(), nb::arg("icon") = static_cast<uint32_t>(MV_MESSAGE_INFO),
          nb::arg("buttons") = static_cast<uint32_t>(MV_MESSAGE_BUTTONS_OK),
          nb::arg("default_button") = static_cast<uint32_t>(MV_MESSAGE_BUTTON_NONE), nb::arg("parent") = nb::none(),
          "Native message box; callback(result: dict) runs once on the UI thread.");
    m.def("dialog_pending_count", [] { return mv_dialog_pending_count(); });

    nb::class_<Tray>(m, "Tray", "A system tray icon with a menu (mv_tray).", nb::type_slots(core_gc_slots<Tray>()))
        .def("__init__",
             [](Tray *self, nb::bytes icon, int32_t width, int32_t height, const std::string &tooltip,
                nb::object callback) { new (self) Tray(std::move(icon), width, height, tooltip, std::move(callback)); },
             nb::arg("icon"), nb::arg("width"), nb::arg("height"), nb::arg("tooltip") = "",
             nb::arg("callback") = nb::none())
        .def("destroy", &Tray::destroy)
        .def("set_menu", &Tray::set_menu, nb::arg("items"), "items: [(id, parent_id, label, flags), ...]")
        .def("set_item_flags", [](Tray &t, uint32_t id, uint32_t flags) {
            check_result(mv_tray_set_item_flags(t.get(), id, flags), "mv_tray_set_item_flags");
        })
        .def("set_tooltip", [](Tray &t, const std::string &s) {
            check_result(mv_tray_set_tooltip(t.get(), s.c_str()), "mv_tray_set_tooltip");
        })
        .def("set_icon", [](Tray &t, nb::bytes icon, int32_t width, int32_t height) {
            const mv_icon_image img = icon_of(icon, width, height);
            check_result(mv_tray_set_icon(t.get(), &img), "mv_tray_set_icon");
        })
        .def_prop_ro("status", [](const Tray &t) { return mv_tray_get_status(t.get()); })
        .def("simulate", [](Tray &t, uint32_t type, uint32_t item_id) {
            check_result(mv_tray_simulate(t.get(), type, item_id), "mv_tray_simulate");
        }, nb::arg("type"), nb::arg("item_id") = 0U, "Tests: act as the tray host would.");
    m.def("tray_count", [] { return mv_tray_count(); });

    m.def("notify", &notify, nb::arg("title"), nb::arg("body") = nb::none(), nb::arg("actions") = nb::none(),
          nb::arg("urgency") = static_cast<uint32_t>(MV_NOTIFICATION_NORMAL), nb::arg("callback") = nb::none(),
          nb::arg("icon") = nb::none(), nb::arg("icon_width") = 0, nb::arg("icon_height") = 0,
          "Show an OS notification; returns its id. callback(event: dict).");
    m.def("close_notification", [](uint32_t id) {
        check_result(mv_notification_close(id), "mv_notification_close");
    });
    register_core_phase6(m);
}

} // namespace miyov_py
