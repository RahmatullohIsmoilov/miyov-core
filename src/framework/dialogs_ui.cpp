// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Layer 2 dialogs: the native dialogs of miyov/desktop.h, and MiyovUI's own
// message box and file dialog where the desktop has none (Linux without a
// portal, kdialog or zenity) or when MIYOV_DIALOG_BACKEND=builtin.
//
// The built-in dialogs are ordinary framework windows owned by the parent:
// keyboard and screen readers work like everywhere else in MiyovUI
// (Tab between controls, Enter accepts, Escape cancels). The parent ignores
// input while one is open.

#include <ui_internal.hpp>
#include <miyov_abi.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <new>
#include <system_error>

namespace miyov::ui {

namespace {

struct FileSpec {
    uint32_t kind = MV_FILE_DIALOG_OPEN;
    uint32_t flags = 0;
    std::string title;
    std::string accept;
    std::string folder;
    std::string file_name;
    std::vector<std::pair<std::string, std::string>> filters;
    uint32_t filter_index = 0;
};

struct MessageSpec {
    std::string title;
    std::string message;
    std::string detail;
    uint32_t icon = MV_MESSAGE_INFO;
    uint32_t buttons = MV_MESSAGE_BUTTONS_OK;
    uint32_t default_button = MV_MESSAGE_BUTTON_NONE;
};

std::string str(const char *s) { return s != nullptr ? std::string(s) : std::string(); }

bool force_builtin() {
    char *env = nullptr;
#if defined(_MSC_VER)
    size_t len = 0;
    if (_dupenv_s(&env, &len, "MIYOV_DIALOG_BACKEND") != 0) {
        env = nullptr;
    }
#else
    env = std::getenv("MIYOV_DIALOG_BACKEND");
#endif
    const bool builtin = env != nullptr && std::strcmp(env, "builtin") == 0;
#if defined(_MSC_VER)
    std::free(env);
#endif
    return builtin;
}

void deliver(mv_dialog_fn cb, void *ud, mv_result status, const std::vector<std::string> &paths,
             uint32_t filter_index, uint32_t button) {
    std::vector<const char *> p;
    for (const std::string &s : paths) {
        p.push_back(s.c_str());
    }
    mv_dialog_result r{};
    r.struct_size = sizeof(r);
    r.status = status;
    r.path_count = static_cast<uint32_t>(p.size());
    r.paths = p.empty() ? nullptr : p.data();
    r.filter_index = filter_index;
    r.button = button;
    r.backend = "builtin";
    cb(&r, ud);
}

bool window_alive(App &app, const UiWindow *w) {
    return w != nullptr && std::any_of(app.windows.begin(), app.windows.end(),
                                       [w](const std::unique_ptr<mv_ui_window> &p) { return p.get() == w; });
}

// Common part of both built-in dialogs: the window, its owner and the
// parent's input block.
struct Builtin {
    App *app = nullptr;
    UiWindow *parent = nullptr;
    UiWindow *window = nullptr;
    bool done = false;

    void block(bool on) {
        if (parent != nullptr && window_alive(*app, parent)) {
            parent->input_blocked += on ? 1 : -1;
        }
    }
    // Closes after the current event (the answer comes from a widget in it).
    void close() {
        block(false);
        if (window != nullptr && !window->closed) {
            window->on_close = nullptr;
            window->destroy_resources();
            try {
                app->closing_popouts.push_back(window);
            } catch (const std::bad_alloc &) {
            }
            mv_wake_event_loop();
        }
    }
};

mv_widget *add(mv_widget *parent, uint32_t kind, const std::string &text = std::string()) {
    mv_widget *w = nullptr;
    if (mv_widget_create(parent, kind, &w) != MV_OK) {
        return nullptr;
    }
    if (!text.empty()) {
        mv_widget_set_text(w, text.c_str());
    }
    return w;
}

void grow(mv_widget *w, bool stretch_cross = true) {
    mv_layout_style st{};
    st.struct_size = sizeof(st);
    mv_widget_get_layout_style(w, &st);
    st.flex_grow = 1.0f;
    st.flex_shrink = 1.0f;
    if (stretch_cross) {
        st.align_self = MV_ALIGN_STRETCH;
    }
    mv_widget_set_layout_style(w, &st);
}

// Makes a window for a built-in dialog. null on failure.
UiWindow *make_window(App &app, UiWindow *parent, const std::string &title, int32_t w, int32_t h) {
    mv_ui_window_desc d{};
    d.struct_size = sizeof(d);
    d.title = title.c_str();
    d.width = w;
    d.height = h;
    d.flags = MV_WINDOW_RESIZABLE;
    d.chrome = parent != nullptr ? parent->chrome : MV_CHROME_APP_DEFAULT;
    mv_ui_window *win = nullptr;
    if (mv_ui_window_create(static_cast<mv_app *>(&app), &d, &win) != MV_OK) {
        return nullptr;
    }
    if (parent != nullptr) {
        mv_ui_window_set_owner(win, static_cast<mv_ui_window *>(parent));
    }
    return win;
}

// ---- message box ---------------------------------------------------------------

struct MsgBox : Builtin {
    MessageSpec spec;
    mv_dialog_fn cb = nullptr;
    void *ud = nullptr;

    void answer(uint32_t button, mv_result status) {
        if (done) {
            return;
        }
        done = true;
        close();
        deliver(cb, ud, status, {}, UINT32_MAX, button);
    }
    // Escape and the close button.
    void dismiss() {
        switch (spec.buttons) {
        case MV_MESSAGE_BUTTONS_OK: answer(MV_MESSAGE_BUTTON_OK, MV_OK); break;
        case MV_MESSAGE_BUTTONS_YES_NO: answer(MV_MESSAGE_BUTTON_NO, MV_OK); break; // as desktop.h says
        default: answer(MV_MESSAGE_BUTTON_CANCEL, MV_OK); break;
        }
    }
};

struct ButtonBinding {
    MsgBox *box = nullptr;
    uint32_t button = 0;
};

const char *button_label(uint32_t b) {
    switch (b) {
    case MV_MESSAGE_BUTTON_OK: return "OK";
    case MV_MESSAGE_BUTTON_CANCEL: return "Cancel";
    case MV_MESSAGE_BUTTON_YES: return "Yes";
    case MV_MESSAGE_BUTTON_NO: return "No";
    default: return "";
    }
}

mv_result show_message_box(App &app, UiWindow *parent, MessageSpec spec, mv_dialog_fn cb, void *ud) {
    struct State {
        MsgBox box;
        std::vector<ButtonBinding> bindings;
    };
    auto state = std::make_shared<State>();
    MsgBox &box = state->box;
    box.app = &app;
    box.parent = parent != nullptr && window_alive(app, parent) ? parent : nullptr;
    box.spec = std::move(spec);
    box.cb = cb;
    box.ud = ud;
    const std::string title = box.spec.title.empty() ? app.name : box.spec.title;
    UiWindow *win = make_window(app, box.parent, title.empty() ? std::string("Message") : title, 420, 200);
    if (win == nullptr) {
        return MV_ERROR_PLATFORM;
    }
    box.window = win;
    win->attachment = state;
    mv_widget *root = win->root.get();
    {
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_widget_get_layout_style(root, &st);
        st.align_items = MV_ALIGN_STRETCH;
        mv_widget_set_layout_style(root, &st);
    }
    static const char *const kIconWords[] = {"Information", "Warning", "Error", "Question"};
    mv_widget *message = add(root, MV_WIDGET_LABEL, box.spec.message);
    if (message != nullptr) {
        // The kind of message is read with it (the icon is not color alone).
        const std::string label = std::string(kIconWords[std::min<uint32_t>(box.spec.icon, 3U)]) + ": " +
                                  box.spec.message;
        mv_widget_set_accessible_label(message, label.c_str());
    }
    if (!box.spec.detail.empty()) {
        add(root, MV_WIDGET_LABEL, box.spec.detail);
    }
    mv_widget *row = add(root, MV_WIDGET_ROW);
    if (row != nullptr) {
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_widget_get_layout_style(row, &st);
        st.justify_content = MV_ALIGN_END;
        st.column_gap = 8.0f;
        st.margin.top = 8.0f;
        mv_widget_set_layout_style(row, &st);
    }
    std::vector<uint32_t> buttons;
    switch (box.spec.buttons) {
    case MV_MESSAGE_BUTTONS_OK_CANCEL: buttons = {MV_MESSAGE_BUTTON_OK, MV_MESSAGE_BUTTON_CANCEL}; break;
    case MV_MESSAGE_BUTTONS_YES_NO: buttons = {MV_MESSAGE_BUTTON_YES, MV_MESSAGE_BUTTON_NO}; break;
    case MV_MESSAGE_BUTTONS_YES_NO_CANCEL:
        buttons = {MV_MESSAGE_BUTTON_YES, MV_MESSAGE_BUTTON_NO, MV_MESSAGE_BUTTON_CANCEL};
        break;
    default: buttons = {MV_MESSAGE_BUTTON_OK}; break;
    }
    state->bindings.reserve(buttons.size());
    mv_widget *focus = nullptr;
    for (uint32_t b : buttons) {
        state->bindings.push_back(ButtonBinding{&box, b});
        mv_widget *btn = row != nullptr ? add(row, MV_WIDGET_BUTTON, button_label(b)) : nullptr;
        if (btn == nullptr) {
            continue;
        }
        mv_widget_connect(
            btn, MV_WIDGET_EVENT_ACTIVATE,
            [](mv_widget *, uint32_t, void *u) {
                auto *bb = static_cast<ButtonBinding *>(u);
                bb->box->answer(bb->button, MV_OK);
            },
            &state->bindings.back(), nullptr);
        if (focus == nullptr || b == box.spec.default_button) {
            focus = btn;
        }
    }
    mv_ui_window_add_shortcut(
        static_cast<mv_ui_window *>(win), MV_KEY_ESCAPE, 0,
        [](mv_ui_window *, uint32_t, void *u) {
            static_cast<MsgBox *>(u)->dismiss();
            return true;
        },
        &box, nullptr);
    win->on_close = [&box] { box.dismiss(); };
    box.block(true);
    if (focus != nullptr) {
        win->set_focus(focus, true);
    }
    return MV_OK;
}

// ---- file dialog ------------------------------------------------------------------

namespace fs = std::filesystem;

bool glob_match(const char *pat, const char *s) {
    // '*' and '?', case-insensitive (file names on Windows; harmless elsewhere).
    if (*pat == '\0') {
        return *s == '\0';
    }
    if (*pat == '*') {
        return glob_match(pat + 1, s) || (*s != '\0' && glob_match(pat, s + 1));
    }
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return *s != '\0' && (*pat == '?' || lower(*pat) == lower(*s)) && glob_match(pat + 1, s + 1);
}

bool matches(const std::string &patterns, const std::string &name) {
    if (patterns.empty()) {
        return true;
    }
    size_t start = 0;
    while (start <= patterns.size()) {
        size_t end = patterns.find(';', start);
        if (end == std::string::npos) {
            end = patterns.size();
        }
        std::string p = patterns.substr(start, end - start);
        while (!p.empty() && p.front() == ' ') {
            p.erase(p.begin());
        }
        if (!p.empty() && glob_match(p.c_str(), name.c_str())) {
            return true;
        }
        start = end + 1;
    }
    return false;
}

std::string u8(const fs::path &p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

fs::path from_u8(const std::string &s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t *>(s.data()), s.size()));
}

struct FileDialog : Builtin {
    FileSpec spec;
    mv_dialog_fn cb = nullptr;
    void *ud = nullptr;
    fs::path folder;
    struct Entry {
        std::string name;
        bool dir = false;
    };
    std::vector<Entry> entries;
    mv_widget *path_label = nullptr;
    mv_widget *list = nullptr;
    mv_widget *name = nullptr;
    mv_widget *filter = nullptr;
    mv_widget *status = nullptr;
    uint32_t filter_index = 0;
    std::vector<std::string> pending; // SAVE: waits for the overwrite answer

    void load(const fs::path &dir) {
        std::error_code ec;
        fs::path d = fs::absolute(dir, ec);
        if (ec || !fs::is_directory(d, ec)) {
            set_status("That folder cannot be opened.");
            return;
        }
        folder = d.lexically_normal();
        entries.clear();
        std::vector<Entry> dirs;
        std::vector<Entry> files;
        for (fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec)) {
            const std::string n = u8(it->path().filename());
            if (n.empty() || n[0] == '.') {
                continue; // hidden files stay hidden
            }
            std::error_code e2;
            if (it->is_directory(e2)) {
                dirs.push_back(Entry{n, true});
            } else if (spec.kind != MV_FILE_DIALOG_FOLDER) {
                const std::string &pats =
                    spec.filters.empty() ? std::string() : spec.filters[filter_index].second;
                if (matches(pats, n)) {
                    files.push_back(Entry{n, false});
                }
            }
        }
        auto by_name = [](const Entry &a, const Entry &b) { return a.name < b.name; };
        std::sort(dirs.begin(), dirs.end(), by_name);
        std::sort(files.begin(), files.end(), by_name);
        entries = std::move(dirs);
        entries.insert(entries.end(), files.begin(), files.end());
        if (path_label != nullptr) {
            mv_widget_set_text(path_label, u8(folder).c_str());
        }
        if (list != nullptr) {
            mv_list_view_set_source(
                list, entries.size(),
                [](size_t i, char *buf, size_t size, void *u) -> size_t {
                    const auto *self = static_cast<FileDialog *>(u);
                    if (i >= self->entries.size()) {
                        return 0;
                    }
                    const Entry &e = self->entries[i];
                    return copy_out(e.dir ? e.name + "/" : e.name, buf, size);
                },
                this);
        }
        set_status("");
    }

    void set_status(const std::string &text) {
        if (status != nullptr) {
            mv_widget_set_text(status, text.c_str());
        }
    }

    std::string name_text() const {
        if (name == nullptr) {
            return std::string();
        }
        const size_t n = mv_widget_get_text(name, nullptr, 0);
        std::string s(n + 1U, '\0');
        mv_widget_get_text(name, s.data(), s.size());
        s.resize(n);
        return s;
    }

    void finish(mv_result status_code, std::vector<std::string> paths) {
        if (done) {
            return;
        }
        done = true;
        close();
        deliver(cb, ud, status_code, paths, spec.filters.empty() ? UINT32_MAX : filter_index,
                MV_MESSAGE_BUTTON_NONE);
    }

    void up() {
        if (folder.has_parent_path() && folder.parent_path() != folder) {
            load(folder.parent_path());
        }
    }

    // A row chosen (Enter or double-click): folders open, files accept.
    void activate_row(size_t row) {
        if (row >= entries.size()) {
            return;
        }
        const Entry e = entries[row];
        if (e.dir) {
            load(folder / from_u8(e.name));
            return;
        }
        if (name != nullptr) {
            mv_widget_set_text(name, e.name.c_str());
        }
        accept();
    }

    void select_row(size_t row) {
        if (row < entries.size() && name != nullptr && (!entries[row].dir || spec.kind == MV_FILE_DIALOG_FOLDER)) {
            mv_widget_set_text(name, entries[row].name.c_str());
        }
    }

    void accept() {
        std::error_code ec;
        const std::string typed = name_text();
        if (spec.kind == MV_FILE_DIALOG_FOLDER) {
            fs::path p = typed.empty() ? folder : folder / from_u8(typed);
            if (!fs::is_directory(p, ec)) {
                set_status("Choose an existing folder.");
                return;
            }
            finish(MV_OK, {u8(p.lexically_normal())});
            return;
        }
        std::vector<std::string> names;
        if (spec.kind == MV_FILE_DIALOG_OPEN && (spec.flags & MV_FILE_DIALOG_MULTIPLE) != 0U) {
            size_t start = 0;
            while (start <= typed.size()) {
                size_t end = typed.find(';', start);
                if (end == std::string::npos) {
                    end = typed.size();
                }
                std::string n = typed.substr(start, end - start);
                while (!n.empty() && n.front() == ' ') {
                    n.erase(n.begin());
                }
                while (!n.empty() && n.back() == ' ') {
                    n.pop_back();
                }
                if (!n.empty()) {
                    names.push_back(n);
                }
                start = end + 1;
            }
        } else if (!typed.empty()) {
            names.push_back(typed);
        }
        if (names.empty()) {
            set_status("Type or choose a file name.");
            return;
        }
        std::vector<std::string> paths;
        for (const std::string &n : names) {
            fs::path p = from_u8(n);
            if (p.is_relative()) {
                p = folder / p;
            }
            p = p.lexically_normal();
            if (fs::is_directory(p, ec)) {
                load(p); // typed a folder: go there
                if (name != nullptr) {
                    mv_widget_set_text(name, "");
                }
                return;
            }
            if (spec.kind == MV_FILE_DIALOG_SAVE) {
                if (!p.has_extension() && !spec.filters.empty()) {
                    // The chosen type's first pattern ("*.png") gives the extension.
                    const std::string &pats = spec.filters[filter_index].second;
                    const size_t star = pats.find("*.");
                    if (star != std::string::npos) {
                        const std::string ext = pats.substr(star + 1, pats.find(';', star) - star - 1);
                        if (ext.find_first_of("*?") == std::string::npos) {
                            p += from_u8(ext);
                        }
                    }
                }
                if (!fs::is_directory(p.parent_path(), ec)) {
                    set_status("That folder does not exist.");
                    return;
                }
            } else if (!fs::is_regular_file(p, ec)) {
                set_status("\"" + n + "\" was not found.");
                return;
            }
            paths.push_back(u8(p));
        }
        if (spec.kind == MV_FILE_DIALOG_SAVE && fs::exists(from_u8(paths[0]), ec)) {
            pending = paths;
            MessageSpec ask;
            ask.title = spec.title.empty() ? std::string("Save") : spec.title;
            ask.message = u8(from_u8(paths[0]).filename()) + " already exists.";
            ask.detail = "Do you want to replace it?";
            ask.icon = MV_MESSAGE_WARNING;
            ask.buttons = MV_MESSAGE_BUTTONS_YES_NO;
            ask.default_button = MV_MESSAGE_BUTTON_NO;
            show_message_box(
                *app, window, ask,
                [](const mv_dialog_result *r, void *u) {
                    auto *self = static_cast<FileDialog *>(u);
                    if (r->status == MV_OK && r->button == MV_MESSAGE_BUTTON_YES) {
                        self->finish(MV_OK, self->pending);
                    }
                },
                this);
            return;
        }
        finish(MV_OK, std::move(paths));
    }
};

mv_result show_file_dialog(App &app, UiWindow *parent, FileSpec spec, mv_dialog_fn cb, void *ud) {
    auto dlg = std::make_shared<FileDialog>();
    FileDialog &d = *dlg;
    d.app = &app;
    d.parent = parent != nullptr && window_alive(app, parent) ? parent : nullptr;
    d.spec = std::move(spec);
    d.cb = cb;
    d.ud = ud;
    d.filter_index = d.spec.filters.empty()
                         ? 0U
                         : std::min<uint32_t>(d.spec.filter_index, static_cast<uint32_t>(d.spec.filters.size()) - 1U);
    std::string title = d.spec.title;
    if (title.empty()) {
        title = d.spec.kind == MV_FILE_DIALOG_SAVE     ? "Save"
                : d.spec.kind == MV_FILE_DIALOG_FOLDER ? "Choose a folder"
                                                       : "Open";
    }
    UiWindow *win = make_window(app, d.parent, title, 560, 440);
    if (win == nullptr) {
        return MV_ERROR_PLATFORM;
    }
    d.window = win;
    win->attachment = dlg;
    mv_widget *root = win->root.get();
    {
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_widget_get_layout_style(root, &st);
        st.align_items = MV_ALIGN_STRETCH;
        st.row_gap = 8.0f;
        mv_widget_set_layout_style(root, &st);
    }
    mv_widget *top = add(root, MV_WIDGET_ROW);
    mv_widget *up = top != nullptr ? add(top, MV_WIDGET_BUTTON, "Up") : nullptr;
    if (up != nullptr) {
        mv_widget_set_accessible_label(up, "Parent folder");
        mv_widget_connect(
            up, MV_WIDGET_EVENT_ACTIVATE, [](mv_widget *, uint32_t, void *u) { static_cast<FileDialog *>(u)->up(); },
            &d, nullptr);
    }
    d.path_label = top != nullptr ? add(top, MV_WIDGET_LABEL) : nullptr;
    d.list = add(root, MV_WIDGET_LIST_VIEW);
    if (d.list != nullptr) {
        grow(d.list);
        mv_widget_set_accessible_label(d.list, "Files and folders");
        mv_widget_connect(
            d.list, MV_WIDGET_EVENT_ACTIVATE,
            [](mv_widget *w, uint32_t, void *u) {
                const double v = mv_widget_get_value(w);
                if (v >= 0.0) {
                    static_cast<FileDialog *>(u)->activate_row(static_cast<size_t>(v));
                }
            },
            &d, nullptr);
        mv_widget_connect(
            d.list, MV_WIDGET_EVENT_CHANGE,
            [](mv_widget *w, uint32_t, void *u) {
                const double v = mv_widget_get_value(w);
                if (v >= 0.0) {
                    static_cast<FileDialog *>(u)->select_row(static_cast<size_t>(v));
                }
            },
            &d, nullptr);
    }
    mv_widget *name_row = add(root, MV_WIDGET_ROW);
    if (name_row != nullptr) {
        add(name_row, MV_WIDGET_LABEL, d.spec.kind == MV_FILE_DIALOG_FOLDER ? "Folder:" : "File name:");
        d.name = add(name_row, MV_WIDGET_TEXT_INPUT, d.spec.file_name);
        if (d.name != nullptr) {
            grow(d.name, false);
            mv_widget_set_accessible_label(d.name, d.spec.kind == MV_FILE_DIALOG_FOLDER ? "Folder" : "File name");
            mv_widget_connect(
                d.name, MV_WIDGET_EVENT_SUBMIT,
                [](mv_widget *, uint32_t, void *u) { static_cast<FileDialog *>(u)->accept(); }, &d, nullptr);
        }
        if (!d.spec.filters.empty()) {
            d.filter = add(name_row, MV_WIDGET_DROPDOWN);
            if (d.filter != nullptr) {
                for (const auto &f : d.spec.filters) {
                    const std::string item = f.first + " (" + f.second + ")";
                    mv_widget_add_item(d.filter, item.c_str());
                }
                mv_widget_set_value(d.filter, d.filter_index);
                mv_widget_set_accessible_label(d.filter, "File type");
                mv_widget_connect(
                    d.filter, MV_WIDGET_EVENT_CHANGE,
                    [](mv_widget *w, uint32_t, void *u) {
                        auto *self = static_cast<FileDialog *>(u);
                        const double v = mv_widget_get_value(w);
                        if (v >= 0.0 && static_cast<size_t>(v) < self->spec.filters.size()) {
                            self->filter_index = static_cast<uint32_t>(v);
                            self->load(self->folder);
                        }
                    },
                    &d, nullptr);
            }
        }
    }
    d.status = add(root, MV_WIDGET_LABEL);
    mv_widget *buttons = add(root, MV_WIDGET_ROW);
    if (buttons != nullptr) {
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_widget_get_layout_style(buttons, &st);
        st.justify_content = MV_ALIGN_END;
        st.column_gap = 8.0f;
        mv_widget_set_layout_style(buttons, &st);
        std::string accept = d.spec.accept;
        if (accept.empty()) {
            accept = d.spec.kind == MV_FILE_DIALOG_SAVE ? "Save" : d.spec.kind == MV_FILE_DIALOG_FOLDER ? "Select"
                                                                                                         : "Open";
        }
        mv_widget *ok = add(buttons, MV_WIDGET_BUTTON, accept);
        mv_widget *cancel = add(buttons, MV_WIDGET_BUTTON, "Cancel");
        if (ok != nullptr) {
            mv_widget_connect(
                ok, MV_WIDGET_EVENT_ACTIVATE,
                [](mv_widget *, uint32_t, void *u) { static_cast<FileDialog *>(u)->accept(); }, &d, nullptr);
        }
        if (cancel != nullptr) {
            mv_widget_connect(
                cancel, MV_WIDGET_EVENT_ACTIVATE,
                [](mv_widget *, uint32_t, void *u) {
                    static_cast<FileDialog *>(u)->finish(MV_ERROR_CANCELLED, {});
                },
                &d, nullptr);
        }
    }
    mv_ui_window_add_shortcut(
        static_cast<mv_ui_window *>(win), MV_KEY_ESCAPE, 0,
        [](mv_ui_window *, uint32_t, void *u) {
            static_cast<FileDialog *>(u)->finish(MV_ERROR_CANCELLED, {});
            return true;
        },
        &d, nullptr);
    mv_ui_window_add_shortcut(
        static_cast<mv_ui_window *>(win), MV_KEY_UP, MV_MOD_ALT,
        [](mv_ui_window *, uint32_t, void *u) {
            static_cast<FileDialog *>(u)->up();
            return true;
        },
        &d, nullptr);
    win->on_close = [&d] { d.finish(MV_ERROR_CANCELLED, {}); };
    std::error_code ec;
    fs::path start = d.spec.folder.empty() ? fs::current_path(ec) : from_u8(d.spec.folder);
    d.load(start);
    if (d.folder.empty()) {
        d.load(fs::current_path(ec));
    }
    d.block(true);
    if (d.name != nullptr) {
        win->set_focus(d.name, true);
    }
    return MV_OK;
}

// ---- native first ---------------------------------------------------------------------

struct NativeCall {
    std::weak_ptr<int> life;
    App *app = nullptr;
    UiWindow *parent = nullptr;
    bool file = false;
    FileSpec file_spec;
    MessageSpec message_spec;
    mv_dialog_fn cb = nullptr;
    void *ud = nullptr;
};

void native_done(const mv_dialog_result *r, void *userdata) {
    std::unique_ptr<NativeCall> call(static_cast<NativeCall *>(userdata));
    if (r->status == MV_ERROR_UNSUPPORTED && !call->life.expired()) {
        UiWindow *parent = window_alive(*call->app, call->parent) ? call->parent : nullptr;
        const mv_result shown =
            call->file ? show_file_dialog(*call->app, parent, std::move(call->file_spec), call->cb, call->ud)
                       : show_message_box(*call->app, parent, std::move(call->message_spec), call->cb, call->ud);
        if (shown == MV_OK) {
            return;
        }
    }
    call->cb(r, call->ud);
}

} // namespace

} // namespace miyov::ui

using miyov::ui::App;
using miyov::ui::UiWindow;

extern "C" {

mv_result mv_ui_file_dialog_show(mv_app *app, mv_ui_window *parent, const mv_file_dialog_desc *desc,
                            mv_dialog_fn callback, void *userdata) {
    mv_file_dialog_desc given;
    if (!miyov::abi::read(desc, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    desc = &given;
    if (app == nullptr || callback == nullptr ||
        desc->kind > MV_FILE_DIALOG_FOLDER || (desc->filter_count > 0 && desc->filters == nullptr) ||
        (parent != nullptr && &parent->app != static_cast<App *>(app))) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    auto call = std::make_unique<miyov::ui::NativeCall>();
    try {
        miyov::ui::FileSpec &s = call->file_spec;
        s.kind = desc->kind;
        s.flags = desc->flags;
        s.title = miyov::ui::str(desc->title);
        s.accept = miyov::ui::str(desc->accept_label);
        s.folder = miyov::ui::str(desc->folder);
        s.file_name = miyov::ui::str(desc->file_name);
        for (uint32_t i = 0; i < desc->filter_count; ++i) {
            if (desc->filters[i].name == nullptr || desc->filters[i].patterns == nullptr) {
                return MV_ERROR_INVALID_ARGUMENT;
            }
            s.filters.emplace_back(desc->filters[i].name, desc->filters[i].patterns);
        }
        s.filter_index = desc->filter_index;
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    UiWindow *p = parent;
    if (miyov::ui::force_builtin()) {
        return miyov::ui::show_file_dialog(*app, p, std::move(call->file_spec), callback, userdata);
    }
    call->life = app->life;
    call->app = app;
    call->parent = p;
    call->file = true;
    call->cb = callback;
    call->ud = userdata;
    mv_file_dialog_desc d = *desc;
    d.struct_size = sizeof(d);
    d.parent = parent != nullptr ? parent->window : desc->parent;
    const mv_result r = mv_file_dialog_show(&d, miyov::ui::native_done, call.get());
    if (r == MV_OK) {
        call.release(); // native_done owns it now
    }
    return r;
}

mv_result mv_ui_message_box_show(mv_app *app, mv_ui_window *parent, const mv_message_box_desc *desc,
                            mv_dialog_fn callback, void *userdata) {
    mv_message_box_desc given;
    if (!miyov::abi::read(desc, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    desc = &given;
    if (app == nullptr || callback == nullptr ||
        desc->message == nullptr || desc->icon > MV_MESSAGE_QUESTION || desc->buttons > MV_MESSAGE_BUTTONS_YES_NO_CANCEL ||
        (parent != nullptr && &parent->app != static_cast<App *>(app))) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    auto call = std::make_unique<miyov::ui::NativeCall>();
    try {
        miyov::ui::MessageSpec &s = call->message_spec;
        s.title = miyov::ui::str(desc->title);
        s.message = desc->message;
        s.detail = miyov::ui::str(desc->detail);
        s.icon = desc->icon;
        s.buttons = desc->buttons;
        s.default_button = desc->default_button;
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    UiWindow *p = parent;
    if (miyov::ui::force_builtin()) {
        return miyov::ui::show_message_box(*app, p, std::move(call->message_spec), callback, userdata);
    }
    call->life = app->life;
    call->app = app;
    call->parent = p;
    call->cb = callback;
    call->ud = userdata;
    mv_message_box_desc d = *desc;
    d.struct_size = sizeof(d);
    d.parent = parent != nullptr ? parent->window : desc->parent;
    const mv_result r = mv_message_box_show(&d, miyov::ui::native_done, call.get());
    if (r == MV_OK) {
        call.release(); // native_done owns it now
    }
    return r;
}

} // extern "C"
