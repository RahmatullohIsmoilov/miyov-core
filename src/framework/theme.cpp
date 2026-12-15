// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-ui (Layer 2): built-in themes for the chrome presets, registered
// through the public vx_register_theme hook exactly as a plugin theme is,
// and token resolution through vx_theme_lookup.

#include <ui_internal.hpp>

#include <algorithm>
#include <cstring>
#include <mutex>

namespace vexel::ui {

namespace {

constexpr vx_color hex(uint32_t v, float a = 1.0f) {
    return vx_color{static_cast<float>((v >> 16U) & 0xFFU) / 255.0f, static_cast<float>((v >> 8U) & 0xFFU) / 255.0f,
                    static_cast<float>(v & 0xFFU) / 255.0f, a};
}

vx_theme_token color(const char *name, vx_color c) {
    vx_theme_token t{};
    t.name = name;
    t.kind = VX_THEME_VALUE_COLOR;
    t.color = c;
    return t;
}

vx_theme_token number(const char *name, float v) {
    vx_theme_token t{};
    t.name = name;
    t.kind = VX_THEME_VALUE_NUMBER;
    t.number = v;
    return t;
}

struct Palette {
    const char *name;
    uint32_t chrome;
    uint32_t window_bg, surface, surface_border, text, text_secondary, text_disabled;
    uint32_t accent, accent_text, control_bg, control_hover, control_pressed, control_border;
    uint32_t focus_ring;
    float focus_alpha;
    uint32_t selection, selection_text;
    uint32_t titlebar_bg, titlebar_text, titlebar_inactive, caption_hover, caption_close_hover;
    float overlay_alpha;
    float radius, titlebar_height, font_size;
};

// Colors follow each platform's own light and dark design language
// (Fluent on Windows 11, macOS Aqua, GNOME Adwaita).
const Palette kPalettes[] = {
    {"win11-light", VX_CHROME_WIN11, 0xF3F3F3, 0xFFFFFF, 0xE5E5E5, 0x1A1A1A, 0x5D5D5D, 0xA0A0A0, 0x005FB8,
     0xFFFFFF, 0xFBFBFB, 0xF6F6F6, 0xF0F0F0, 0xD0D0D0, 0x000000, 0.9f, 0x0078D4, 0xFFFFFF, 0xF3F3F3, 0x1A1A1A,
     0x8A8A8A, 0xE5E5E5, 0xC42B1C, 0.30f, 4.0f, 32.0f, 14.0f},
    {"win11-dark", VX_CHROME_WIN11, 0x202020, 0x2B2B2B, 0x1D1D1D, 0xFFFFFF, 0xC5C5C5, 0x787878, 0x60CDFF,
     0x000000, 0x2D2D2D, 0x323232, 0x272727, 0x3A3A3A, 0xFFFFFF, 0.9f, 0x0078D4, 0xFFFFFF, 0x202020, 0xFFFFFF,
     0x9A9A9A, 0x2D2D2D, 0xC42B1C, 0.45f, 4.0f, 32.0f, 14.0f},
    {"macos-light", VX_CHROME_MACOS, 0xECECEC, 0xFFFFFF, 0xD9D9D9, 0x1D1D1F, 0x6E6E73, 0xB0B0B0, 0x007AFF,
     0xFFFFFF, 0xFFFFFF, 0xF5F5F5, 0xE5E5E5, 0xC8C8C8, 0x007AFF, 0.55f, 0xB3D7FF, 0x1D1D1F, 0xE8E8E8, 0x1D1D1F,
     0x9A9A9F, 0xD8D8D8, 0xFF5F57, 0.25f, 6.0f, 38.0f, 14.0f},
    {"macos-dark", VX_CHROME_MACOS, 0x1E1E1E, 0x2A2A2A, 0x3A3A3A, 0xF5F5F7, 0x98989D, 0x5C5C5F, 0x0A84FF,
     0xFFFFFF, 0x3A3A3C, 0x48484A, 0x2C2C2E, 0x4A4A4C, 0x0A84FF, 0.6f, 0x3F638B, 0xFFFFFF, 0x2D2D2D, 0xF5F5F7,
     0x7C7C80, 0x3A3A3C, 0xFF5F57, 0.45f, 6.0f, 38.0f, 14.0f},
    {"linux-light", VX_CHROME_LINUX, 0xFAFAFA, 0xFFFFFF, 0xDEDEDE, 0x1E1E1E, 0x77767B, 0xB0AFB3, 0x3584E4,
     0xFFFFFF, 0xEBEBEB, 0xE0E0E0, 0xD4D4D4, 0xD0D0D0, 0x3584E4, 0.55f, 0x3584E4, 0xFFFFFF, 0xEBEBEB, 0x1E1E1E,
     0x8F8F93, 0xDCDCDC, 0xD6D6D6, 0.30f, 6.0f, 46.0f, 14.0f},
    {"linux-dark", VX_CHROME_LINUX, 0x242424, 0x303030, 0x1C1C1C, 0xFFFFFF, 0x9A9996, 0x5E5C64, 0x3584E4,
     0xFFFFFF, 0x3A3A3A, 0x454545, 0x505050, 0x1C1C1C, 0x78AEED, 0.6f, 0x3584E4, 0xFFFFFF, 0x303030, 0xFFFFFF,
     0x8F8F93, 0x454545, 0x505050, 0.45f, 6.0f, 46.0f, 14.0f},
};

// Token storage for each built-in theme (vx_register_theme copies it, the
// names are string literals).
std::vector<vx_theme_token> tokens_for(const Palette &p) {
    return {
        color("window.background", hex(p.window_bg)),
        color("surface", hex(p.surface)),
        color("surface.border", hex(p.surface_border)),
        color("text", hex(p.text)),
        color("text.secondary", hex(p.text_secondary)),
        color("text.disabled", hex(p.text_disabled)),
        color("accent", hex(p.accent)),
        color("accent.text", hex(p.accent_text)),
        color("control.background", hex(p.control_bg)),
        color("control.hover", hex(p.control_hover)),
        color("control.pressed", hex(p.control_pressed)),
        color("control.border", hex(p.control_border)),
        color("focus.ring", hex(p.focus_ring, p.focus_alpha)),
        color("selection", hex(p.selection)),
        color("selection.text", hex(p.selection_text)),
        color("titlebar.background", hex(p.titlebar_bg)),
        color("titlebar.text", hex(p.titlebar_text)),
        color("titlebar.inactive", hex(p.titlebar_inactive)),
        color("caption.hover", hex(p.caption_hover)),
        color("caption.close.hover", hex(p.caption_close_hover)),
        color("overlay", vx_color{0.0f, 0.0f, 0.0f, p.overlay_alpha}),
        color("shadow", vx_color{0.0f, 0.0f, 0.0f, p.overlay_alpha + 0.05f}),
        number("control.radius", p.radius),
        number("titlebar.height", p.titlebar_height),
        number("font.size", p.font_size),
    };
}

std::once_flag g_register_once;

} // namespace

void register_builtin_themes() {
    std::call_once(g_register_once, [] {
        for (const Palette &p : kPalettes) {
            const std::vector<vx_theme_token> tokens = tokens_for(p);
            vx_theme_vtable vt{};
            vt.struct_size = sizeof(vt);
            vt.abi_version = VX_API_VERSION;
            vt.name = p.name;
            vt.chrome = p.chrome;
            vt.tokens = tokens.data();
            vt.token_count = tokens.size();
            vx_theme_id id = 0;
            (void)vx_register_theme(&vt, &id); // ALREADY_EXISTS if an app re-registers: fine
        }
    });
}

const char *builtin_theme_name(uint32_t chrome, uint32_t scheme) {
    const bool dark = scheme == VX_COLOR_SCHEME_DARK;
    switch (chrome) {
    case VX_CHROME_MACOS:
        return dark ? "macos-dark" : "macos-light";
    case VX_CHROME_LINUX:
        return dark ? "linux-dark" : "linux-light";
    case VX_CHROME_WIN11:
        return dark ? "win11-dark" : "win11-light";
    default:
#if defined(_WIN32)
        return dark ? "win11-dark" : "win11-light";
#else
        return dark ? "linux-dark" : "linux-light";
#endif
    }
}

// Widget text uses the platform's UI font with every chrome preset: the
// presets change the title bar, caption buttons, colors and radii, not the
// text, so switching them never reshapes or reflows the window's text (with
// a different font per preset, a window full of text took a whole frame or
// more to reshape on the switch). Apps choose another font with
// vx_app_set_font_family.
const char *preset_font_family(uint32_t chrome) {
    (void)chrome;
#if defined(_WIN32)
    return "Segoe UI Variable Text, Segoe UI, sans-serif";
#elif defined(__APPLE__)
    return "SF Pro Text, Helvetica Neue, sans-serif";
#else
    return "Cantarell, Ubuntu, Noto Sans, DejaVu Sans, sans-serif";
#endif
}

void resolve_theme(const std::string &name, const char *fallback, Theme &out) {
    out.name = name;
    auto col = [&](const char *token, vx_color &dst) {
        vx_theme_token t{};
        if ((vx_theme_lookup(name.c_str(), token, &t) == VX_OK && t.kind == VX_THEME_VALUE_COLOR) ||
            (vx_theme_lookup(fallback, token, &t) == VX_OK && t.kind == VX_THEME_VALUE_COLOR)) {
            dst = t.color;
        }
    };
    auto num = [&](const char *token, float &dst) {
        vx_theme_token t{};
        if ((vx_theme_lookup(name.c_str(), token, &t) == VX_OK && t.kind == VX_THEME_VALUE_NUMBER) ||
            (vx_theme_lookup(fallback, token, &t) == VX_OK && t.kind == VX_THEME_VALUE_NUMBER)) {
            dst = t.number;
        }
    };
    col("window.background", out.window_bg);
    col("surface", out.surface);
    col("surface.border", out.surface_border);
    col("text", out.text);
    col("text.secondary", out.text_secondary);
    col("text.disabled", out.text_disabled);
    col("accent", out.accent);
    col("accent.text", out.accent_text);
    col("control.background", out.control_bg);
    col("control.hover", out.control_hover);
    col("control.pressed", out.control_pressed);
    col("control.border", out.control_border);
    col("focus.ring", out.focus_ring);
    col("selection", out.selection);
    col("selection.text", out.selection_text);
    col("titlebar.background", out.titlebar_bg);
    col("titlebar.text", out.titlebar_text);
    col("titlebar.inactive", out.titlebar_inactive);
    col("caption.hover", out.caption_hover);
    col("caption.close.hover", out.caption_close_hover);
    col("overlay", out.overlay);
    col("shadow", out.shadow);
    num("control.radius", out.control_radius);
    num("titlebar.height", out.titlebar_height);
    num("font.size", out.font_size);
    out.font_size = std::max(6.0f, std::min(out.font_size, 48.0f));
}

} // namespace vexel::ui
