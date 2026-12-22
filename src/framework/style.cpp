// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2), Phase 6 theming: accent colors (the desktop's by
// default, read through mv_desktop_get_appearance and followed live),
// app-wide font size, and named styles (token overrides inherited down the
// widget tree).
//
// A widget's theme is its window's theme with the token overrides of its
// nearest styled ancestor's style chain applied. Each window caches one
// Theme per style name; the cache is rebuilt when the window's theme or any
// style changes, so painting never resolves tokens.

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

namespace miyov::ui {

namespace {

float luminance(mv_color c) {
    auto lin = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
    return 0.2126f * lin(c.r) + 0.7152f * lin(c.g) + 0.0722f * lin(c.b);
}

float contrast(mv_color a, mv_color b) {
    const float la = luminance(a) + 0.05f;
    const float lb = luminance(b) + 0.05f;
    return la > lb ? la / lb : lb / la;
}

mv_color opaque(mv_color c) { return mv_color{c.r, c.g, c.b, 1.0f}; }

// Lighten or darken `c` toward `toward` until it reaches `ratio` against
// `bg` (WCAG 1.4.11 asks 3:1 for controls, 4.5:1 for text such as links).
mv_color with_contrast(mv_color c, mv_color bg, mv_color toward, float ratio) {
    mv_color out = c;
    for (int i = 0; i < 20 && contrast(out, bg) < ratio; ++i) {
        out = mix(out, toward, 0.1f);
    }
    return out;
}

void appearance_cb(const mv_appearance *a, void *userdata) {
    if (a != nullptr) {
        static_cast<App *>(userdata)->appearance_changed(*a);
    }
}

const mv_style *find_style(const App &app, const std::string &name) {
    for (const auto &s : app.styles) {
        if (s->name == name) {
            return s.get();
        }
    }
    return nullptr;
}

void apply_style(const App &app, const mv_style &st, Theme &t, bool dark, int depth) {
    if (depth > 16) {
        return; // a cycle of bases
    }
    if (!st.base.empty()) {
        if (const mv_style *b = find_style(app, st.base)) {
            apply_style(app, *b, t, dark, depth + 1);
        }
    }
    for (const auto &[token, c] : st.colors) {
        if (token == "accent") {
            apply_accent(t, c, dark); // derived tokens follow, explicit ones below win
        }
    }
    for (const auto &[token, c] : st.colors) {
        if (token == "accent") {
            continue;
        }
        if (mv_color *slot = theme_color_slot(t, token)) {
            *slot = c;
        }
    }
    for (const auto &[token, v] : st.numbers) {
        if (float *slot = theme_number_slot(t, token)) {
            *slot = token == "font.size" ? std::clamp(v, 6.0f, 48.0f) : v;
        }
    }
    if (st.has_family) {
        t.font_family = st.family;
    }
    if (st.size > 0.0f) {
        t.font_size = std::clamp(st.size, 6.0f, 48.0f);
    }
    if (st.weight != 0) {
        t.font_weight = st.weight;
    }
}

void restyle_all(App &app) {
    ++app.style_generation;
    for (auto &w : app.windows) {
        w->styled_themes.clear();
        // Fonts may change: re-measure and repaint everything.
        w->refresh_theme();
    }
}

bool valid_color(mv_color c) {
    return std::isfinite(c.r) && std::isfinite(c.g) && std::isfinite(c.b) && std::isfinite(c.a);
}

} // namespace

mv_color *theme_color_slot(Theme &t, const std::string &token) {
    struct Entry {
        const char *name;
        mv_color Theme::*field;
    };
    static const Entry kEntries[] = {
        {"window.background", &Theme::window_bg},
        {"surface", &Theme::surface},
        {"surface.border", &Theme::surface_border},
        {"text", &Theme::text},
        {"text.secondary", &Theme::text_secondary},
        {"text.disabled", &Theme::text_disabled},
        {"accent", &Theme::accent},
        {"accent.text", &Theme::accent_text},
        {"control.background", &Theme::control_bg},
        {"control.hover", &Theme::control_hover},
        {"control.pressed", &Theme::control_pressed},
        {"control.border", &Theme::control_border},
        {"focus.ring", &Theme::focus_ring},
        {"selection", &Theme::selection},
        {"selection.text", &Theme::selection_text},
        {"titlebar.background", &Theme::titlebar_bg},
        {"titlebar.text", &Theme::titlebar_text},
        {"titlebar.inactive", &Theme::titlebar_inactive},
        {"caption.hover", &Theme::caption_hover},
        {"caption.close.hover", &Theme::caption_close_hover},
        {"overlay", &Theme::overlay},
        {"shadow", &Theme::shadow},
        {"link", &Theme::link},
    };
    for (const Entry &e : kEntries) {
        if (token == e.name) {
            return &(t.*(e.field));
        }
    }
    return nullptr;
}

float *theme_number_slot(Theme &t, const std::string &token) {
    if (token == "control.radius") {
        return &t.control_radius;
    }
    if (token == "titlebar.height") {
        return &t.titlebar_height;
    }
    if (token == "font.size") {
        return &t.font_size;
    }
    return nullptr;
}

void apply_accent(Theme &t, mv_color accent, bool dark) {
    accent = opaque(accent);
    // Fills (buttons, toggles, checked boxes): the accent itself on light
    // themes; on dark ones a lighter tint, as Windows 11 and GNOME do, so
    // it stands out from the dark surface.
    mv_color fill = dark ? with_contrast(mix(accent, mv_color{1, 1, 1, 1}, 0.35f), t.window_bg, mv_color{1, 1, 1, 1}, 3.0f)
                         : with_contrast(accent, t.window_bg, mv_color{0, 0, 0, 1}, 3.0f);
    t.accent = fill;
    const mv_color white{1.0f, 1.0f, 1.0f, 1.0f};
    const mv_color black{0.0f, 0.0f, 0.0f, 1.0f};
    // Text on the accent: white whenever it is readable (4.5:1), as Windows
    // and GNOME draw it; black only on light accents. Picking the higher
    // contrast alone chose black on Windows' default blue (#0078D4: 4.5 vs
    // 4.6), dark digits on the calendar's selected day.
    const auto text_on = [&white, &black](mv_color bg) {
        const float cw = contrast(white, bg);
        return cw >= 4.5f || cw >= contrast(black, bg) ? white : black;
    };
    t.accent_text = text_on(fill);
    t.selection = accent;
    t.selection_text = text_on(accent);
    t.link = with_contrast(fill, t.window_bg, dark ? white : black, 4.5f);
    // The focus ring keeps the theme's (high-contrast black or white)
    // ring: it has to be visible on accent-colored controls too.
}

const Theme &UiWindow::styled_theme(const std::string &style_name) {
    if (styled_key != (theme_generation ^ (app.style_generation << 32U))) {
        styled_themes.clear();
        styled_key = theme_generation ^ (app.style_generation << 32U);
    }
    auto it = styled_themes.find(style_name);
    if (it != styled_themes.end()) {
        return *it->second;
    }
    const mv_style *st = find_style(app, style_name);
    if (st == nullptr) {
        return theme;
    }
    std::unique_ptr<Theme> t;
    try {
        t = std::make_unique<Theme>(theme);
        apply_style(app, *st, *t, app.dark(), 0);
        const Theme &ref = *t;
        styled_themes.emplace(style_name, std::move(t));
        return ref;
    } catch (const std::bad_alloc &) {
        return theme;
    }
}

void App::ensure_appearance() {
    if (desktop_read) {
        return;
    }
    desktop_read = true;
    desktop = mv_appearance{};
    desktop.struct_size = sizeof(desktop);
    mv_desktop_get_appearance(&desktop);
    if (appearance_watch == 0) {
        mv_desktop_watch_appearance(appearance_cb, this, &appearance_watch);
    }
    if ((follow_system & MV_FOLLOW_COLOR_SCHEME) != 0U && desktop.color_scheme != MV_APPEARANCE_SCHEME_NO_PREFERENCE) {
        scheme = desktop.color_scheme == MV_APPEARANCE_SCHEME_DARK ? MV_COLOR_SCHEME_DARK : MV_COLOR_SCHEME_LIGHT;
    }
}

void App::appearance_changed(const mv_appearance &a) {
    const bool accent_changed = a.has_accent != desktop.has_accent ||
                                (a.has_accent && (a.accent.r != desktop.accent.r || a.accent.g != desktop.accent.g ||
                                                  a.accent.b != desktop.accent.b));
    desktop = a;
    desktop.struct_size = sizeof(desktop);
    desktop_read = true;
    bool retheme = accent_changed && (follow_system & MV_FOLLOW_ACCENT) != 0U && !has_accent_override;
    if ((follow_system & MV_FOLLOW_COLOR_SCHEME) != 0U && a.color_scheme != MV_APPEARANCE_SCHEME_NO_PREFERENCE) {
        const uint32_t s = a.color_scheme == MV_APPEARANCE_SCHEME_DARK ? MV_COLOR_SCHEME_DARK : MV_COLOR_SCHEME_LIGHT;
        if (s != scheme) {
            scheme = s;
            retheme = true;
        }
    }
    if (retheme) {
        themes_changed();
    }
    if (!animations_enabled(*this)) {
        // Motion turned off: running animations jump to their end.
        for (const Animation &an : animations.list) {
            mv_animation_cancel(static_cast<mv_app *>(this), an.id, true);
        }
    }
}

void styles_destroy_all(App &app) { app.styles.clear(); }

// Called from UiWindow::refresh_theme after the theme's own tokens.
void apply_app_overrides(App &app, Theme &t) {
    app.ensure_appearance();
    if (app.has_accent_override) {
        apply_accent(t, app.accent_override, app.dark());
    } else if ((app.follow_system & MV_FOLLOW_ACCENT) != 0U && app.desktop.has_accent) {
        apply_accent(t, app.desktop.accent, app.dark());
    } else {
        t.link = with_contrast(t.accent, t.window_bg, app.dark() ? mv_color{1, 1, 1, 1} : mv_color{0, 0, 0, 1}, 4.5f);
    }
    if (app.font_size_override > 0.0f) {
        t.font_size = app.font_size_override;
    }
}

} // namespace miyov::ui

using miyov::ui::App;

// ---- the widget's theme -------------------------------------------------------------

const miyov::ui::Theme &mv_widget::theme() const {
    const uint64_t key = window->theme_generation ^ (window->app.style_generation << 32U);
    if (theme_cache != nullptr && theme_cache_key == key) {
        return *theme_cache;
    }
    const mv_widget *styled = this;
    while (styled != nullptr && styled->style_name.empty()) {
        styled = styled->parent;
    }
    theme_cache = styled == nullptr ? &window->theme : &window->styled_theme(styled->style_name);
    theme_cache_key = key;
    return *theme_cache;
}

extern "C" {

mv_result mv_app_set_follow_system(mv_app *app, uint32_t flags) {
    constexpr uint32_t kAll = MV_FOLLOW_ACCENT | MV_FOLLOW_COLOR_SCHEME | MV_FOLLOW_REDUCED_MOTION;
    if (app == nullptr || (flags & ~kAll) != 0U) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    app->follow_system = flags;
    app->desktop_read = false; // re-read: the scheme may apply now
    app->ensure_appearance();
    app->themes_changed();
    return MV_OK;
}

uint32_t mv_app_get_follow_system(const mv_app *app) { return app != nullptr ? app->follow_system : 0U; }

mv_result mv_app_set_accent_color(mv_app *app, const mv_color *accent) {
    if (app == nullptr || (accent != nullptr && !miyov::ui::valid_color(*accent))) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    app->has_accent_override = accent != nullptr;
    if (accent != nullptr) {
        app->accent_override = mv_color{std::clamp(accent->r, 0.0f, 1.0f), std::clamp(accent->g, 0.0f, 1.0f),
                                        std::clamp(accent->b, 0.0f, 1.0f), 1.0f};
    }
    app->themes_changed();
    return MV_OK;
}

mv_color mv_app_get_accent_color(const mv_app *app) {
    if (app == nullptr) {
        return mv_color{0.0f, 0.0f, 0.0f, 0.0f};
    }
    if (!app->windows.empty()) {
        return app->windows.front()->theme.accent;
    }
    miyov::ui::Theme t;
    miyov::ui::resolve_theme(miyov::ui::builtin_theme_name(app->chrome, app->scheme),
                             miyov::ui::builtin_theme_name(app->chrome, app->scheme), t);
    miyov::ui::apply_app_overrides(*const_cast<mv_app *>(app), t);
    return t.accent;
}

mv_result mv_app_set_font_size(mv_app *app, float size) {
    if (app == nullptr || !std::isfinite(size) || size < 0.0f || (size > 0.0f && (size < 6.0f || size > 48.0f))) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    app->font_size_override = size;
    app->themes_changed();
    return MV_OK;
}

mv_result mv_style_create(mv_app *app, const char *name, const char *base_name, mv_style **out_style) {
    if (out_style != nullptr) {
        *out_style = nullptr;
    }
    if (app == nullptr || name == nullptr || name[0] == '\0' || out_style == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (miyov::ui::find_style(*app, name) != nullptr) {
        return MV_ERROR_ALREADY_EXISTS;
    }
    try {
        auto s = std::make_unique<mv_style>();
        s->app = app;
        s->name = name;
        s->base = base_name != nullptr ? base_name : "";
        *out_style = s.get();
        app->styles.push_back(std::move(s));
    } catch (const std::bad_alloc &) {
        *out_style = nullptr;
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_style *mv_style_find(const mv_app *app, const char *name) {
    if (app == nullptr || name == nullptr) {
        return nullptr;
    }
    return const_cast<mv_style *>(miyov::ui::find_style(*app, name));
}

mv_result mv_style_set_color(mv_style *style, const char *token, mv_color color) {
    if (style == nullptr || token == nullptr || !miyov::ui::valid_color(color)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    miyov::ui::Theme probe;
    if (miyov::ui::theme_color_slot(probe, token) == nullptr) {
        return MV_ERROR_NOT_FOUND;
    }
    try {
        style->colors[token] = color;
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    miyov::ui::restyle_all(*style->app);
    return MV_OK;
}

mv_result mv_style_set_number(mv_style *style, const char *token, float value) {
    if (style == nullptr || token == nullptr || !std::isfinite(value)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    miyov::ui::Theme probe;
    if (miyov::ui::theme_number_slot(probe, token) == nullptr) {
        return MV_ERROR_NOT_FOUND;
    }
    try {
        style->numbers[token] = value;
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    miyov::ui::restyle_all(*style->app);
    return MV_OK;
}

mv_result mv_style_set_font(mv_style *style, const char *family_chain, float size, uint32_t weight) {
    if (style == nullptr || !std::isfinite(size) || weight > 1000U) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    try {
        if (family_chain != nullptr) {
            style->has_family = family_chain[0] != '\0';
            style->family = family_chain;
        }
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    if (size > 0.0f) {
        style->size = size;
    }
    if (weight != 0U) {
        style->weight = weight;
    }
    miyov::ui::restyle_all(*style->app);
    return MV_OK;
}

mv_result mv_widget_set_style_name(mv_widget *widget, const char *style_name) {
    if (widget == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    const std::string name = style_name != nullptr ? style_name : "";
    if (name == widget->style_name) {
        return MV_OK;
    }
    try {
        widget->style_name = name;
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    // Every widget's cached theme pointer is keyed by the style generation.
    ++widget->window->app.style_generation;
    // Its subtree may change fonts: re-measure and repaint it.
    std::vector<mv_widget *> stack{widget};
    while (!stack.empty()) {
        mv_widget *w = stack.back();
        stack.pop_back();
        w->on_theme_changed();
        if (w->node != nullptr) {
            mv_layout_node_mark_dirty(w->node);
        }
        for (auto &c : w->children) {
            stack.push_back(c.get());
        }
    }
    widget->relayout();
    widget->window->damage(widget->visible);
    return MV_OK;
}

size_t mv_widget_get_style_name(const mv_widget *widget, char *buffer, size_t buffer_size) {
    return miyov::ui::copy_out(widget != nullptr ? widget->style_name : std::string(), buffer, buffer_size);
}

mv_result mv_widget_get_theme_color(const mv_widget *widget, const char *token, mv_color *out_color) {
    if (widget == nullptr || token == nullptr || out_color == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    miyov::ui::Theme t = widget->theme();
    const mv_color *slot = miyov::ui::theme_color_slot(t, token);
    if (slot == nullptr) {
        return MV_ERROR_NOT_FOUND;
    }
    *out_color = *slot;
    return MV_OK;
}

mv_result mv_widget_get_theme_number(const mv_widget *widget, const char *token, float *out_value) {
    if (widget == nullptr || token == nullptr || out_value == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    miyov::ui::Theme t = widget->theme();
    const float *slot = miyov::ui::theme_number_slot(t, token);
    if (slot == nullptr) {
        return MV_ERROR_NOT_FOUND;
    }
    *out_value = *slot;
    return MV_OK;
}

} // extern "C"
