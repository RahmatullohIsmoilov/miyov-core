// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-window drag and drop: the state every backend shares and the public
// C API. Backends translate their protocol (OLE, XDND, wl_data_device) into
// post_drag() / post_drop() calls and read the app's answer
// (mv_window_set_drop_action) back from the returned action.
//
// A drag started by this process (mv_window_start_drag) is remembered in
// SelfDrag so that drops on the process's own windows are marked
// `from_self` and the source learns the outcome (MV_EVENT_DRAG_FINISHED).
// Headless windows have no OS drag: their drags stay inside the process and
// are driven by mv_window_simulate_drop().

#include "window_impl.hpp"
#include <miyov_abi.hpp>
#include <miyov/testing.h>

#include <algorithm>
#include <cstring>
#include <new>

namespace miyov::window {

namespace {

bool known_window(const mv_window *w) {
    EventLoop &loop = EventLoop::instance();
    std::lock_guard<std::mutex> lock(loop.mutex);
    return is_registered_locked(w) && !w->closed;
}

void deliver(mv_window *w, const mv_event &ev) {
    EventLoop &loop = EventLoop::instance();
    post_event(w, ev);
    if (loop.modal_drag_depth > 0) {
        // Win32 DoDragDrop started by this process: the OS loop owns the
        // thread until the drag ends, so deliver now (the app's callback
        // runs nested inside mv_window_start_drag).
        dispatch_nested();
    }
}

int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

size_t copy_out(const std::string &text, char *buffer, size_t size) {
    if (buffer != nullptr && size > 0) {
        size_t n = std::min(text.size(), size - 1U);
        while (n > 0 && n < text.size() && (static_cast<unsigned char>(text[n]) & 0xC0U) == 0x80U) {
            --n; // do not cut a code point
        }
        std::memcpy(buffer, text.data(), n);
        buffer[n] = '\0';
    }
    return text.size();
}

bool payload_from(const mv_drag_data *data, DragPayload &out) {
    out = DragPayload{};
    if (data == nullptr) {
        return true;
    }
    mv_drag_data given;
    if (!miyov::abi::read(data, given)) {
        return false;
    }
    data = &given;
    if (data->text != nullptr) {
        const size_t n = data->text_length == SIZE_MAX ? std::strlen(data->text) : data->text_length;
        out.text.assign(data->text, n);
        out.has_text = true;
    }
    if (data->file_count > 0) {
        if (data->files == nullptr) {
            return false;
        }
        for (uint32_t i = 0; i < data->file_count; ++i) {
            if (data->files[i] == nullptr || data->files[i][0] == '\0') {
                return false;
            }
            out.files.emplace_back(data->files[i]);
        }
    }
    return true;
}

} // namespace

SelfDrag &self_drag() {
    static SelfDrag drag;
    return drag;
}

void window_destroyed_dnd(mv_window *w) {
    SelfDrag &d = self_drag();
    if (d.active && d.source == w) {
        d = SelfDrag{};
    }
}

uint32_t effective_drop_action(const mv_window &w) {
    if (!w.drag_inside) {
        return MV_DRAG_ACTION_NONE;
    }
    const uint32_t allowed = w.drag_allowed != 0U ? w.drag_allowed : static_cast<uint32_t>(MV_DRAG_ACTION_COPY);
    return (w.drop_action & allowed) != 0U ? w.drop_action : static_cast<uint32_t>(MV_DRAG_ACTION_NONE);
}

uint32_t post_drag(mv_window *w, uint32_t type, mv_point logical, uint32_t formats, uint32_t allowed,
                   uint32_t modifiers) {
    if (w == nullptr || w->closed) {
        return MV_DRAG_ACTION_NONE;
    }
    const bool accepts = (formats & w->drop_formats) != 0U;
    if (type == MV_EVENT_DRAG_ENTER) {
        if (!accepts) {
            return MV_DRAG_ACTION_NONE;
        }
        w->drag_inside = true;
        w->drop_action = MV_DRAG_ACTION_NONE;
        w->drag_allowed = allowed;
    } else if (!w->drag_inside) {
        return MV_DRAG_ACTION_NONE;
    }
    mv_event ev = make_event(w, type);
    ev.data.drag.position = logical;
    ev.data.drag.formats = formats;
    ev.data.drag.actions = allowed;
    ev.data.drag.modifiers = modifiers;
    ev.data.drag.from_self = self_drag().active;
    if (type == MV_EVENT_DRAG_LEAVE) {
        w->drag_inside = false;
    }
    deliver(w, ev);
    return effective_drop_action(*w);
}

uint32_t post_drop(mv_window *w, mv_point logical, DragPayload &&data, uint32_t allowed, uint32_t modifiers) {
    if (w == nullptr || w->closed || !w->drag_inside) {
        return MV_DRAG_ACTION_NONE;
    }
    w->drag_allowed = allowed;
    const uint32_t action = effective_drop_action(*w);
    const uint32_t formats = data.formats();
    w->drop_data = std::move(data);
    w->drag_inside = false;
    if (action == MV_DRAG_ACTION_NONE) {
        // Refused: the app sees the drag leave instead.
        mv_event ev = make_event(w, MV_EVENT_DRAG_LEAVE);
        ev.data.drag.from_self = self_drag().active;
        deliver(w, ev);
        return action;
    }
    mv_event ev = make_event(w, MV_EVENT_DROP);
    ev.data.drag.position = logical;
    ev.data.drag.formats = formats;
    ev.data.drag.actions = allowed;
    ev.data.drag.action = action;
    ev.data.drag.modifiers = modifiers;
    ev.data.drag.from_self = self_drag().active;
    deliver(w, ev);
    return action;
}

void finish_self_drag(uint32_t action) {
    SelfDrag &d = self_drag();
    if (!d.active) {
        return;
    }
    mv_window *source = d.source;
    d = SelfDrag{};
    if (source != nullptr && known_window(source)) {
        mv_event ev = make_event(source, MV_EVENT_DRAG_FINISHED);
        ev.data.drag.action = action;
        ev.data.drag.from_self = true;
        post_event(source, ev);
        wake_platform();
    }
}

std::vector<std::string> paths_from_uri_list(const std::string &uri_list) {
    std::vector<std::string> paths;
    size_t start = 0;
    while (start < uri_list.size()) {
        size_t end = uri_list.find('\n', start);
        if (end == std::string::npos) {
            end = uri_list.size();
        }
        std::string line = uri_list.substr(start, end - start);
        start = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == '\0')) {
            line.pop_back();
        }
        if (line.empty() || line[0] == '#') {
            continue; // comments (RFC 2483)
        }
        // file:///path or file://localhost/path; other hosts and schemes are
        // not local files.
        std::string rest;
        if (line.compare(0, 8, "file:///") == 0) {
            rest = line.substr(7);
        } else if (line.compare(0, 17, "file://localhost/") == 0) {
            rest = line.substr(16);
        } else {
            continue;
        }
        std::string path;
        for (size_t i = 0; i < rest.size(); ++i) {
            if (rest[i] == '%' && i + 2 < rest.size() + 0 && hex_value(rest[i + 1]) >= 0 &&
                hex_value(rest[i + 2]) >= 0) {
                path.push_back(static_cast<char>(hex_value(rest[i + 1]) * 16 + hex_value(rest[i + 2])));
                i += 2;
            } else {
                path.push_back(rest[i]);
            }
        }
        if (!path.empty() && path.find('\0') == std::string::npos) {
            paths.push_back(std::move(path));
        }
    }
    return paths;
}

std::string file_uri(const std::string &path) {
    static const char *hex = "0123456789ABCDEF";
    std::string uri = "file://";
    for (const char ch : path) {
        const auto c = static_cast<unsigned char>(ch);
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                           c == '/' || c == '-' || c == '_' || c == '.' || c == '~';
        if (plain) {
            uri.push_back(static_cast<char>(c));
        } else {
            uri.push_back('%');
            uri.push_back(hex[c >> 4U]);
            uri.push_back(hex[c & 0x0FU]);
        }
    }
    return uri;
}

std::string uri_list_from_paths(const std::vector<std::string> &paths) {
    std::string out;
    for (const std::string &p : paths) {
        out += file_uri(p);
        out += "\r\n";
    }
    return out;
}

} // namespace miyov::window

using miyov::window::DragPayload;

extern "C" {

mv_result mv_window_set_drop_target(mv_window *window, uint32_t formats) {
    if (window == nullptr || (formats & ~static_cast<uint32_t>(MV_DRAG_FORMAT_TEXT | MV_DRAG_FORMAT_FILES)) != 0U) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (window->closed) {
        return MV_ERROR_INVALID_STATE;
    }
    if (window->native) {
        const mv_result r = window->native->set_drop_target(formats);
        if (MV_FAILED(r)) {
            return r;
        }
    }
    window->drop_formats = formats;
    if (formats == 0U) {
        window->drag_inside = false;
    }
    return MV_OK;
}

mv_result mv_window_set_drop_action(mv_window *window, uint32_t action) {
    if (window == nullptr || (action != MV_DRAG_ACTION_NONE && action != MV_DRAG_ACTION_COPY &&
                              action != MV_DRAG_ACTION_MOVE && action != MV_DRAG_ACTION_LINK)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    const bool changed = window->drop_action != action;
    window->drop_action = action;
    if (changed && window->drag_inside && window->native) {
        window->native->drop_action_changed();
    }
    return MV_OK;
}

uint32_t mv_window_get_drop_action(const mv_window *window) {
    return window != nullptr ? miyov::window::effective_drop_action(*window)
                             : static_cast<uint32_t>(MV_DRAG_ACTION_NONE);
}

size_t mv_drag_get_text(const mv_window *window, char *buffer, size_t buffer_size) {
    if (buffer != nullptr && buffer_size > 0) {
        buffer[0] = '\0';
    }
    if (window == nullptr || !window->drop_data.has_text) {
        return 0;
    }
    return miyov::window::copy_out(window->drop_data.text, buffer, buffer_size);
}

uint32_t mv_drag_get_file_count(const mv_window *window) {
    return window != nullptr ? static_cast<uint32_t>(window->drop_data.files.size()) : 0U;
}

size_t mv_drag_get_file(const mv_window *window, uint32_t index, char *buffer, size_t buffer_size) {
    if (buffer != nullptr && buffer_size > 0) {
        buffer[0] = '\0';
    }
    if (window == nullptr || index >= window->drop_data.files.size()) {
        return 0;
    }
    return miyov::window::copy_out(window->drop_data.files[index], buffer, buffer_size);
}

mv_result mv_window_start_drag(mv_window *window, const mv_drag_data *data, uint32_t allowed_actions) {
    constexpr uint32_t all = MV_DRAG_ACTION_COPY | MV_DRAG_ACTION_MOVE | MV_DRAG_ACTION_LINK;
    if (window == nullptr || data == nullptr || allowed_actions == 0U || (allowed_actions & ~all) != 0U) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    DragPayload payload;
    try {
        if (!miyov::window::payload_from(data, payload)) {
            return MV_ERROR_INVALID_ARGUMENT;
        }
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    if (payload.formats() == 0U) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (window->closed) {
        return MV_ERROR_INVALID_STATE;
    }
    miyov::window::SelfDrag &drag = miyov::window::self_drag();
    if (drag.active) {
        return MV_ERROR_INVALID_STATE;
    }
    try {
        drag.payload = payload;
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    drag.active = true;
    drag.source = window;
    drag.allowed = allowed_actions;
    mv_result r = MV_ERROR_UNSUPPORTED;
    if (window->native) {
        r = window->native->start_drag(payload, allowed_actions);
    }
    if (r == MV_ERROR_UNSUPPORTED) {
        // Headless: the drag stays in the process; mv_window_simulate_drop
        // moves it over this process's windows.
        return MV_OK;
    }
    if (MV_FAILED(r)) {
        drag = miyov::window::SelfDrag{};
    }
    return r;
}

mv_result mv_window_simulate_drop(mv_window *window, uint32_t type, mv_point position, const mv_drag_data *data,
                                  uint32_t allowed_actions) {
    if (window == nullptr || (type != MV_EVENT_DRAG_ENTER && type != MV_EVENT_DRAG_OVER &&
                              type != MV_EVENT_DRAG_LEAVE && type != MV_EVENT_DROP)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (!miyov::window::known_window(window)) {
        return MV_ERROR_INVALID_STATE;
    }
    DragPayload payload;
    miyov::window::SelfDrag &self = miyov::window::self_drag();
    try {
        if (data != nullptr) {
            if (!miyov::window::payload_from(data, payload)) {
                return MV_ERROR_INVALID_ARGUMENT;
            }
        } else if (self.active) {
            payload = self.payload; // a drag this process started
        }
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    if (allowed_actions == 0U) {
        allowed_actions = self.active ? self.allowed : static_cast<uint32_t>(MV_DRAG_ACTION_COPY);
    }
    uint32_t formats = payload.formats();
    if (data != nullptr && type == MV_EVENT_DRAG_ENTER) {
        window->simulated_formats = formats;
    } else if (data == nullptr && !self.active && type != MV_EVENT_DRAG_ENTER) {
        formats = window->simulated_formats; // OVER / LEAVE of a simulated drag: the ENTER's data
    }
    if (type == MV_EVENT_DRAG_ENTER || type == MV_EVENT_DROP) {
        if ((formats & window->drop_formats) == 0U) {
            return MV_ERROR_INVALID_STATE;
        }
    }
    if ((type == MV_EVENT_DRAG_OVER || type == MV_EVENT_DRAG_LEAVE) && !window->drag_inside) {
        return MV_ERROR_INVALID_STATE;
    }
    if (type == MV_EVENT_DROP) {
        if (!window->drag_inside) {
            return MV_ERROR_INVALID_STATE; // simulate DRAG_ENTER (and let the app answer) first
        }
        const uint32_t action = miyov::window::post_drop(window, position, std::move(payload), allowed_actions, 0);
        if (self.active) {
            miyov::window::finish_self_drag(action);
        }
    } else {
        miyov::window::post_drag(window, type, position, formats, allowed_actions, 0);
    }
    miyov::window::wake_platform();
    return MV_OK;
}

} // extern "C"
