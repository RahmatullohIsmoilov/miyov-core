// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-ui (Layer 2): public plugin hooks vx_register_widget_class() and
// vx_register_theme(). vexel-pro attaches only through these entry points.

#include <ui_internal.hpp>
#include <vexel/vexel.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <vector>

namespace {

struct WidgetClass {
    vx_widget_class_id id = 0;
    std::string name;
    vx_widget_class_vtable vtable{};
};

struct ThemeToken {
    std::string name;
    vx_theme_token value{};
};

struct Theme {
    vx_theme_id id = 0;
    std::string name;
    std::vector<ThemeToken> tokens;
    vx_theme_vtable vtable{};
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

vx_result vx_register_widget_class(const vx_widget_class_vtable *vtable,
                                   vx_widget_class_id *out_id) {
    if (out_id != nullptr) {
        *out_id = 0;
    }
    if (vtable == nullptr || vtable->struct_size < sizeof(vx_widget_class_vtable) ||
        !non_empty(vtable->class_name) || vtable->create == nullptr ||
        vtable->destroy == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (!vx_api_version_compatible(vtable->abi_version)) {
        return VX_ERROR_ABI_MISMATCH;
    }
    Registry &reg = Registry::instance();
    std::lock_guard<std::mutex> lock(reg.mutex);
    try {
        const std::string name = vtable->class_name;
        const bool exists =
            std::any_of(reg.widget_classes.begin(), reg.widget_classes.end(),
                        [&name](const WidgetClass &c) { return c.name == name; });
        if (exists) {
            return VX_ERROR_ALREADY_EXISTS;
        }
        WidgetClass wc;
        wc.id = reg.next_widget_id++;
        wc.name = name;
        wc.vtable = *vtable;
        wc.vtable.struct_size = sizeof(vx_widget_class_vtable);
        wc.vtable.class_name = nullptr; // host keeps its own copy in `name`
        reg.widget_classes.push_back(std::move(wc));
        if (out_id != nullptr) {
            *out_id = reg.widget_classes.back().id;
        }
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    return VX_OK;
}

vx_result vx_unregister_widget_class(vx_widget_class_id id) {
    vx_widget_class_vtable removed{};
    {
        Registry &reg = Registry::instance();
        std::lock_guard<std::mutex> lock(reg.mutex);
        auto it = std::find_if(reg.widget_classes.begin(), reg.widget_classes.end(),
                               [id](const WidgetClass &c) { return c.id == id; });
        if (it == reg.widget_classes.end()) {
            return VX_ERROR_NOT_FOUND;
        }
        removed = it->vtable;
        reg.widget_classes.erase(it);
    }
    if (removed.class_destroy != nullptr) {
        removed.class_destroy(removed.class_userdata);
    }
    return VX_OK;
}

vx_result vx_find_widget_class(const char *class_name, vx_widget_class_id *out_id) {
    if (!non_empty(class_name) || out_id == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    Registry &reg = Registry::instance();
    std::lock_guard<std::mutex> lock(reg.mutex);
    for (const WidgetClass &c : reg.widget_classes) {
        if (c.name == class_name) {
            *out_id = c.id;
            return VX_OK;
        }
    }
    *out_id = 0;
    return VX_ERROR_NOT_FOUND;
}

size_t vx_widget_class_count(void) {
    Registry &reg = Registry::instance();
    std::lock_guard<std::mutex> lock(reg.mutex);
    return reg.widget_classes.size();
}

/* Themes ------------------------------------------------------------------ */

vx_result vx_register_theme(const vx_theme_vtable *vtable, vx_theme_id *out_id) {
    if (out_id != nullptr) {
        *out_id = 0;
    }
    if (vtable == nullptr || vtable->struct_size < sizeof(vx_theme_vtable) ||
        !non_empty(vtable->name) || vtable->chrome > VX_CHROME_LINUX ||
        (vtable->tokens == nullptr && vtable->token_count != 0)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < vtable->token_count; ++i) {
        if (!non_empty(vtable->tokens[i].name) || vtable->tokens[i].kind > VX_THEME_VALUE_NUMBER) {
            return VX_ERROR_INVALID_ARGUMENT;
        }
    }
    if (!vx_api_version_compatible(vtable->abi_version)) {
        return VX_ERROR_ABI_MISMATCH;
    }
    Registry &reg = Registry::instance();
    std::lock_guard<std::mutex> lock(reg.mutex);
    try {
        const std::string name = vtable->name;
        const bool exists = std::any_of(reg.themes.begin(), reg.themes.end(),
                                        [&name](const Theme &t) { return t.name == name; });
        if (exists) {
            return VX_ERROR_ALREADY_EXISTS;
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
        theme.vtable.struct_size = sizeof(vx_theme_vtable);
        theme.vtable.name = nullptr;
        theme.vtable.tokens = nullptr;
        theme.vtable.token_count = 0;
        reg.themes.push_back(std::move(theme));
        if (out_id != nullptr) {
            *out_id = reg.themes.back().id;
        }
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    return VX_OK;
}

vx_result vx_unregister_theme(vx_theme_id id) {
    vx_theme_vtable removed{};
    {
        Registry &reg = Registry::instance();
        std::lock_guard<std::mutex> lock(reg.mutex);
        auto it = std::find_if(reg.themes.begin(), reg.themes.end(),
                               [id](const Theme &t) { return t.id == id; });
        if (it == reg.themes.end()) {
            return VX_ERROR_NOT_FOUND;
        }
        removed = it->vtable;
        reg.themes.erase(it);
    }
    if (removed.destroy != nullptr) {
        removed.destroy(removed.userdata);
    }
    return VX_OK;
}

vx_result vx_find_theme(const char *theme_name, vx_theme_id *out_id) {
    if (!non_empty(theme_name) || out_id == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    Registry &reg = Registry::instance();
    std::lock_guard<std::mutex> lock(reg.mutex);
    for (const Theme &t : reg.themes) {
        if (t.name == theme_name) {
            *out_id = t.id;
            return VX_OK;
        }
    }
    *out_id = 0;
    return VX_ERROR_NOT_FOUND;
}

vx_result vx_theme_lookup(const char *theme_name, const char *token_name,
                          vx_theme_token *out_token) {
    if (!non_empty(theme_name) || !non_empty(token_name) || out_token == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    vx_theme_vtable vt{};
    vx_theme_token found{};
    bool have_static = false;
    {
        Registry &reg = Registry::instance();
        std::lock_guard<std::mutex> lock(reg.mutex);
        auto it = std::find_if(reg.themes.begin(), reg.themes.end(),
                               [theme_name](const Theme &t) { return t.name == theme_name; });
        if (it == reg.themes.end()) {
            return VX_ERROR_NOT_FOUND;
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
        vx_theme_token dynamic{};
        if (vt.resolve_token(vt.userdata, token_name, &dynamic) == VX_OK) {
            dynamic.name = token_name;
            *out_token = dynamic;
            return VX_OK;
        }
    }
    if (!have_static) {
        return VX_ERROR_NOT_FOUND;
    }
    found.name = token_name;
    *out_token = found;
    return VX_OK;
}

size_t vx_theme_count(void) {
    Registry &reg = Registry::instance();
    std::lock_guard<std::mutex> lock(reg.mutex);
    return reg.themes.size();
}

} // extern "C"

// Lookup for vx_widget_create_custom (widget.cpp). The copy's class_name
// points at the registry's own string and is only valid for this call.
bool vexel::ui::widget_class_vtable(vx_widget_class_id id, vx_widget_class_vtable &out) {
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
