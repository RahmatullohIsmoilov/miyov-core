// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2): public plugin hooks mv_register_widget_class() and
// mv_register_theme(). miyov-pro attaches only through these entry points.

#include <ui_internal.hpp>
#include <miyov_abi.hpp>
#include <miyov/miyov.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <vector>

namespace {

struct WidgetClass {
    mv_widget_class_id id = 0;
    std::string name;
    mv_widget_class_vtable vtable{};
};

struct ThemeToken {
    std::string name;
    mv_theme_token value{};
};

struct Theme {
    mv_theme_id id = 0;
    std::string name;
    std::vector<ThemeToken> tokens;
    mv_theme_vtable vtable{};
};

struct Registry {
    std::mutex mutex;
    std::vector<WidgetClass> widget_classes;
    std::vector<Theme> themes;
    uint32_t next_widget_id = 1;
    uint32_t next_theme_id = 1;

    static Registry &instance() {
        static Registry registry;
        return registry;
    }
};

bool non_empty(const char *s) { return s != nullptr && s[0] != '\0'; }

} // namespace

extern "C" {

/* Widget classes ---------------------------------------------------------- */

mv_result mv_register_widget_class(const mv_widget_class_vtable *vtable,
                                   mv_widget_class_id *out_id) {
    if (out_id != nullptr) {
        *out_id = 0;
    }
    mv_widget_class_vtable given;
    if (!miyov::abi::read(vtable, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    vtable = &given;
    if (!non_empty(vtable->class_name) || vtable->create == nullptr ||
        vtable->destroy == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (!mv_api_version_compatible(vtable->abi_version)) {
        return MV_ERROR_ABI_MISMATCH;
    }
    Registry &reg = Registry::instance();
    std::lock_guard<std::mutex> lock(reg.mutex);
    try {
        const std::string name = vtable->class_name;
        const bool exists =
            std::any_of(reg.widget_classes.begin(), reg.widget_classes.end(),
                        [&name](const WidgetClass &c) { return c.name == name; });
        if (exists) {
            return MV_ERROR_ALREADY_EXISTS;
        }
        WidgetClass wc;
        wc.id = reg.next_widget_id++;
        wc.name = name;
        wc.vtable = *vtable;
        wc.vtable.struct_size = sizeof(mv_widget_class_vtable);
        wc.vtable.class_name = nullptr; // host keeps its own copy in `name`
        reg.widget_classes.push_back(std::move(wc));
        if (out_id != nullptr) {
            *out_id = reg.widget_classes.back().id;
        }
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_result mv_unregister_widget_class(mv_widget_class_id id) {
    mv_widget_class_vtable removed{};
    {
        Registry &reg = Registry::instance();
        std::lock_guard<std::mutex> lock(reg.mutex);
        auto it = std::find_if(reg.widget_classes.begin(), reg.widget_classes.end(),
                               [id](const WidgetClass &c) { return c.id == id; });
        if (it == reg.widget_classes.end()) {
            return MV_ERROR_NOT_FOUND;
        }
        removed = it->vtable;
        reg.widget_classes.erase(it);
    }
    if (removed.class_destroy != nullptr) {
        removed.class_destroy(removed.class_userdata);
    }
    return MV_OK;
}

mv_result mv_find_widget_class(const char *class_name, mv_widget_class_id *out_id) {
    if (!non_empty(class_name) || out_id == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    Registry &reg = Registry::instance();
    std::lock_guard<std::mutex> lock(reg.mutex);
    for (const WidgetClass &c : reg.widget_classes) {
        if (c.name == class_name) {
            *out_id = c.id;
            return MV_OK;
        }
    }
    *out_id = 0;
    return MV_ERROR_NOT_FOUND;
}

size_t mv_widget_class_count(void) {
    Registry &reg = Registry::instance();
    std::lock_guard<std::mutex> lock(reg.mutex);
    return reg.widget_classes.size();
}

/* Themes ------------------------------------------------------------------ */

mv_result mv_register_theme(const mv_theme_vtable *vtable, mv_theme_id *out_id) {
    if (out_id != nullptr) {
        *out_id = 0;
    }
    mv_theme_vtable given;
    if (!miyov::abi::read(vtable, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    vtable = &given;
    if (!non_empty(vtable->name) || vtable->chrome > MV_CHROME_LINUX ||
        (vtable->tokens == nullptr && vtable->token_count != 0)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < vtable->token_count; ++i) {
        if (!non_empty(vtable->tokens[i].name) || vtable->tokens[i].kind > MV_THEME_VALUE_NUMBER) {
            return MV_ERROR_INVALID_ARGUMENT;
        }
    }
    if (!mv_api_version_compatible(vtable->abi_version)) {
        return MV_ERROR_ABI_MISMATCH;
    }
    Registry &reg = Registry::instance();
    std::lock_guard<std::mutex> lock(reg.mutex);
    try {
        const std::string name = vtable->name;
        const bool exists = std::any_of(reg.themes.begin(), reg.themes.end(),
                                        [&name](const Theme &t) { return t.name == name; });
        if (exists) {
            return MV_ERROR_ALREADY_EXISTS;
        }
        Theme theme;
        theme.id = reg.next_theme_id++;
        theme.name = name;
        theme.tokens.reserve(vtable->token_count);
        for (size_t i = 0; i < vtable->token_count; ++i) {
            ThemeToken tok;
            tok.name = vtable->tokens[i].name;
            tok.value = vtable->tokens[i];
            tok.value.name = nullptr; // re-pointed at lookup time
            theme.tokens.push_back(std::move(tok));
        }
        theme.vtable = *vtable;
        theme.vtable.struct_size = sizeof(mv_theme_vtable);
        theme.vtable.name = nullptr;
        theme.vtable.tokens = nullptr;
        theme.vtable.token_count = 0;
        reg.themes.push_back(std::move(theme));
        if (out_id != nullptr) {
            *out_id = reg.themes.back().id;
        }
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_result mv_unregister_theme(mv_theme_id id) {
    mv_theme_vtable removed{};
    {
        Registry &reg = Registry::instance();
        std::lock_guard<std::mutex> lock(reg.mutex);
        auto it = std::find_if(reg.themes.begin(), reg.themes.end(),
                               [id](const Theme &t) { return t.id == id; });
        if (it == reg.themes.end()) {
            return MV_ERROR_NOT_FOUND;
        }
        removed = it->vtable;
        reg.themes.erase(it);
    }
    if (removed.destroy != nullptr) {
        removed.destroy(removed.userdata);
    }
    return MV_OK;
}

mv_result mv_find_theme(const char *theme_name, mv_theme_id *out_id) {
    if (!non_empty(theme_name) || out_id == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    Registry &reg = Registry::instance();
    std::lock_guard<std::mutex> lock(reg.mutex);
    for (const Theme &t : reg.themes) {
        if (t.name == theme_name) {
            *out_id = t.id;
            return MV_OK;
        }
    }
    *out_id = 0;
    return MV_ERROR_NOT_FOUND;
}

mv_result mv_theme_lookup(const char *theme_name, const char *token_name,
                          mv_theme_token *out_token) {
    if (!non_empty(theme_name) || !non_empty(token_name) || out_token == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    mv_theme_vtable vt{};
    mv_theme_token found{};
    bool have_static = false;
    {
        Registry &reg = Registry::instance();
        std::lock_guard<std::mutex> lock(reg.mutex);
        auto it = std::find_if(reg.themes.begin(), reg.themes.end(),
                               [theme_name](const Theme &t) { return t.name == theme_name; });
        if (it == reg.themes.end()) {
            return MV_ERROR_NOT_FOUND;
        }
        vt = it->vtable;
        for (const ThemeToken &tok : it->tokens) {
            if (tok.name == token_name) {
                found = tok.value;
                have_static = true;
                break;
            }
        }
    }
    if (vt.resolve_token != nullptr) {
        mv_theme_token dynamic{};
        if (vt.resolve_token(vt.userdata, token_name, &dynamic) == MV_OK) {
            dynamic.name = token_name;
            *out_token = dynamic;
            return MV_OK;
        }
    }
    if (!have_static) {
        return MV_ERROR_NOT_FOUND;
    }
    found.name = token_name;
    *out_token = found;
    return MV_OK;
}

size_t mv_theme_count(void) {
    Registry &reg = Registry::instance();
    std::lock_guard<std::mutex> lock(reg.mutex);
    return reg.themes.size();
}

} // extern "C"

// Lookup for mv_widget_create_custom (widget.cpp). The copy's class_name
// points at the registry's own string and is only valid for this call.
bool miyov::ui::widget_class_vtable(mv_widget_class_id id, mv_widget_class_vtable &out) {
    Registry &reg = Registry::instance();
    std::lock_guard<std::mutex> lock(reg.mutex);
    for (const WidgetClass &c : reg.widget_classes) {
        if (c.id == id) {
            out = c.vtable;
            out.class_name = nullptr;
            return true;
        }
    }
    return false;
}
