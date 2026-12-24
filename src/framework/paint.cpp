// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2): drawing helpers over the public miyov-render and
// miyov-text APIs: rounded controls, focus rings, shaped text and line icons.

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace miyov::ui {

uint64_t now_ns() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count());
}

mv_rect intersect(const mv_rect &a, const mv_rect &b) {
    const float x0 = std::max(a.x, b.x);
    const float y0 = std::max(a.y, b.y);
    const float x1 = std::min(a.x + a.width, b.x + b.width);
    const float y1 = std::min(a.y + a.height, b.y + b.height);
    if (x1 <= x0 || y1 <= y0) {
        return mv_rect{0.0f, 0.0f, 0.0f, 0.0f};
    }
    return mv_rect{x0, y0, x1 - x0, y1 - y0};
}

mv_rect unite(const mv_rect &a, const mv_rect &b) {
    if (empty(a)) {
        return b;
    }
    if (empty(b)) {
        return a;
    }
    const float x0 = std::min(a.x, b.x);
    const float y0 = std::min(a.y, b.y);
    const float x1 = std::max(a.x + a.width, b.x + b.width);
    const float y1 = std::max(a.y + a.height, b.y + b.height);
    return mv_rect{x0, y0, x1 - x0, y1 - y0};
}

mv_color mix(mv_color a, mv_color b, float t) {
    return mv_color{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}

std::string utf8_copy(const char *s) { return s != nullptr ? std::string(s) : std::string(); }

size_t copy_out(const std::string &s, char *buffer, size_t size) {
    if (buffer != nullptr && size > 0) {
        size_t n = std::min(s.size(), size - 1U);
        while (n > 0 && n < s.size() && (static_cast<unsigned char>(s[n]) & 0xC0U) == 0x80U) {
            --n;
        }
        std::memcpy(buffer, s.data(), n);
        buffer[n] = '\0';
    }
    return s.size();
}

// ---- TextBlock ------------------------------------------------------------------

bool TextBlock::update(mv_text_context *ctx, mv_font *font, const std::string &text, float max_width,
                       uint32_t align) {
    if (layout_ && font == font_ && text == text_ && max_width == max_width_ && align == align_) {
        return false;
    }
    layout_.reset();
    font_ = font;
    text_ = text;
    max_width_ = max_width;
    align_ = align;
    size_ = mv_size{0.0f, 0.0f};
    baseline_ = 0.0f;
    if (ctx == nullptr || font == nullptr) {
        return true;
    }
    mv_text_layout_desc d{};
    d.struct_size = sizeof(d);
    d.utf8 = text.data();
    d.utf8_length = text.size();
    d.font = font;
    d.max_width = max_width;
    d.align = align;
    mv_text_layout *raw = nullptr;
    if (mv_text_layout_create(ctx, &d, &raw) == MV_OK) {
        layout_.reset(raw);
        mv_text_metrics m{};
        mv_text_layout_get_metrics(raw, &m);
        size_ = mv_size{m.width, m.height};
        mv_text_line line{};
        if (mv_text_layout_get_line(raw, 0, &line) == MV_OK) {
            baseline_ = line.baseline;
        }
        if (text.empty()) {
            mv_font_metrics fm{};
            mv_font_get_metrics(font, &fm);
            size_.height = std::max(size_.height, fm.line_height);
        }
    }
    return true;
}

// ---- IconStrip --------------------------------------------------------------------

namespace {

struct Seg {
    float x0, y0, x1, y1;
};

float seg_distance(const Seg &g, float px, float py) {
    const float dx = g.x1 - g.x0;
    const float dy = g.y1 - g.y0;
    const float len2 = dx * dx + dy * dy;
    const float t = len2 > 0.0f ? std::clamp(((px - g.x0) * dx + (py - g.y0) * dy) / len2, 0.0f, 1.0f) : 0.0f;
    const float ex = g.x0 + t * dx - px;
    const float ey = g.y0 + t * dy - py;
    return std::sqrt(ex * ex + ey * ey);
}

uint64_t next_icon_id() {
    static std::atomic<uint64_t> counter{0x1C0B000000000000ULL}; // apart from glyph atlas ids
    return ++counter;
}

} // namespace

void IconStrip::build(float scale, float logical_size) {
    if (scale == built_scale_ && logical_size == built_size_) {
        return;
    }
    built_scale_ = scale;
    built_size_ = logical_size;
    const int count = static_cast<int>(Icon::Count);
    const float s = logical_size * scale;           // icon box, physical
    cell_ = static_cast<int32_t>(std::ceil(s)) + 2; // + 1 px of anti-aliasing each side
    const float hw = 0.5f * std::max(1.0f, scale) * (logical_size >= 12.0f ? 1.4f : 1.0f); // half stroke
    pixels_.assign(static_cast<size_t>(cell_) * static_cast<size_t>(count) * static_cast<size_t>(cell_), 0);
    const float o = (static_cast<float>(cell_) - s) * 0.5f;
    for (int icon = 0; icon < count; ++icon) {
        std::vector<Seg> segs;
        const float a = o + hw;
        const float b = o + s - hw;
        const float m = o + s * 0.5f;
        switch (static_cast<Icon>(icon)) {
        case Icon::Check:
            segs = {{a, m + s * 0.02f, o + s * 0.4f, b - s * 0.08f}, {o + s * 0.4f, b - s * 0.08f, b, a + s * 0.1f}};
            break;
        case Icon::ChevronDown:
            segs = {{a + s * 0.1f, o + s * 0.35f, m, o + s * 0.68f}, {m, o + s * 0.68f, b - s * 0.1f, o + s * 0.35f}};
            break;
        case Icon::Close:
            segs = {{a, a, b, b}, {b, a, a, b}};
            break;
        case Icon::Minimize:
            segs = {{a, m, b, m}};
            break;
        case Icon::Maximize:
            segs = {{a, a, b, a}, {b, a, b, b}, {b, b, a, b}, {a, b, a, a}};
            break;
        case Icon::ChevronRight:
            segs = {{o + s * 0.35f, a + s * 0.1f, o + s * 0.68f, m}, {o + s * 0.68f, m, o + s * 0.35f, b - s * 0.1f}};
            break;
        case Icon::ChevronLeft:
            segs = {{o + s * 0.65f, a + s * 0.1f, o + s * 0.32f, m}, {o + s * 0.32f, m, o + s * 0.65f, b - s * 0.1f}};
            break;
        case Icon::ChevronUp:
            segs = {{a + s * 0.1f, o + s * 0.65f, m, o + s * 0.32f}, {m, o + s * 0.32f, b - s * 0.1f, o + s * 0.65f}};
            break;
        default: { // restore: a front window and the edge of one behind it
            const float d = s * 0.22f;
            segs = {{a, a + d, b - d, a + d}, {b - d, a + d, b - d, b}, {b - d, b, a, b}, {a, b, a, a + d},
                    {a + d, a, b, a},         {b, a, b, b - d},         {a + d, a, a + d, a + d},
                    {b - d, b - d, b, b - d}};
            break;
        }
        }
        for (int32_t y = 0; y < cell_; ++y) {
            for (int32_t x = 0; x < cell_; ++x) {
                const float px = static_cast<float>(x) + 0.5f;
                const float py = static_cast<float>(y) + 0.5f;
                float d = 1e9f;
                for (const Seg &g : segs) {
                    d = std::min(d, seg_distance(g, px, py));
                }
                const float cover = std::clamp(hw + 0.5f - d, 0.0f, 1.0f);
                pixels_[static_cast<size_t>(y) * static_cast<size_t>(cell_) * static_cast<size_t>(count) +
                        static_cast<size_t>(icon * cell_ + x)] = static_cast<uint8_t>(std::lround(cover * 255.0f));
            }
        }
    }
    view_ = mv_image_view{};
    view_.struct_size = sizeof(view_);
    view_.format = MV_PIXEL_A8;
    view_.width = cell_ * count;
    view_.height = cell_;
    view_.stride = cell_ * count;
    view_.pixels = pixels_.data();
    view_.id = next_icon_id(); // a new image whenever the size changes
    view_.version = 1;
    view_.dirty_base_version = 0;
    view_.dirty = mv_irect{0, 0, view_.width, view_.height};
}

void IconStrip::draw(mv_canvas *canvas, Icon icon, mv_point center, float scale, mv_color color) const {
    if (cell_ == 0) {
        return;
    }
    mv_image_quad q{};
    q.dst_x = static_cast<int32_t>(std::lround(center.x * scale)) - cell_ / 2;
    q.dst_y = static_cast<int32_t>(std::lround(center.y * scale)) - cell_ / 2;
    q.src_x = static_cast<int32_t>(icon) * cell_;
    q.src_y = 0;
    q.width = cell_;
    q.height = cell_;
    mv_canvas_draw_image_quads(canvas, &view_, &q, 1, color);
}

// ---- TrafficLights ------------------------------------------------------------------

void TrafficLights::build(float scale) {
    if (scale == built_scale_) {
        return;
    }
    built_scale_ = scale;
    // A whole number of physical pixels and one shared center: the disc is
    // perfectly round and every symbol is symmetrical in it at any scale.
    const int32_t diameter = std::max(1, static_cast<int32_t>(std::lround(12.0f * scale)));
    cell_ = diameter + 2; // + 1 px of anti-aliasing each side
    constexpr int count = static_cast<int>(Light::Count);
    pixels_.assign(static_cast<size_t>(cell_) * static_cast<size_t>(cell_) * static_cast<size_t>(count), 0);
    const float u = static_cast<float>(diameter) / 12.0f; // one logical pixel of the design
    const float radius = 6.0f * u;
    const float mid = static_cast<float>(cell_) * 0.5f;
    const auto cover = [](float distance) { return std::clamp(0.5f - distance, 0.0f, 1.0f); };
    // Coverage of `light` at (x, y), relative to the center, y down.
    const auto shape = [&](Light light, float x, float y) {
        const float disc = std::sqrt(x * x + y * y) - radius;
        switch (light) {
        case Light::Disc:
            return cover(disc);
        case Light::Rim: // the outer half pixel of the disc
            return cover(disc) - cover(disc + 0.5f * u);
        case Light::Close: {
            const float e = 2.25f * u;
            const float d = std::min(seg_distance(Seg{-e, -e, e, e}, x, y), seg_distance(Seg{e, -e, -e, e}, x, y));
            return cover(d - 0.55f * u);
        }
        case Light::Minimize:
            return cover(seg_distance(Seg{-2.9f * u, 0.0f, 2.9f * u, 0.0f}, x, y) - 0.7f * u);
        default:
            break;
        }
        // Zoom and unzoom: a triangle toward the top right and the same one
        // turned by 180 degrees; fold the second onto the first.
        if (x < y) {
            std::swap(x, y);
        }
        const float diagonal = (x - y) * 0.70710678f; // distance from the line between them
        if (light == Light::Zoom) {                   // right angles outside
            const float e = 2.9f * u;
            return cover(std::max({x - e, -y - e, 1.0f * u - diagonal}));
        }
        const float g = 0.45f * u; // right angles at the center
        return cover(std::max({g - x, y + g, diagonal - 3.1f * u}));
    };
    for (int i = 0; i < count; ++i) {
        for (int32_t y = 0; y < cell_; ++y) {
            for (int32_t x = 0; x < cell_; ++x) {
                const float c = shape(static_cast<Light>(i), static_cast<float>(x) + 0.5f - mid,
                                      static_cast<float>(y) + 0.5f - mid);
                pixels_[static_cast<size_t>(y) * static_cast<size_t>(cell_) * static_cast<size_t>(count) +
                        static_cast<size_t>(i * cell_ + x)] = static_cast<uint8_t>(std::lround(c * 255.0f));
            }
        }
    }
    view_ = mv_image_view{};
    view_.struct_size = sizeof(view_);
    view_.format = MV_PIXEL_A8;
    view_.width = cell_ * count;
    view_.height = cell_;
    view_.stride = cell_ * count;
    view_.pixels = pixels_.data();
    view_.id = next_icon_id(); // a new image whenever the scale changes
    view_.version = 1;
    view_.dirty_base_version = 0;
    view_.dirty = mv_irect{0, 0, view_.width, view_.height};
}

void TrafficLights::draw(mv_canvas *canvas, Light light, mv_point center, float scale, mv_color color) const {
    if (cell_ == 0) {
        return;
    }
    const float half = static_cast<float>(cell_) * 0.5f;
    mv_image_quad q{};
    q.dst_x = static_cast<int32_t>(std::lround(center.x * scale - half));
    q.dst_y = static_cast<int32_t>(std::lround(center.y * scale - half));
    q.src_x = static_cast<int32_t>(light) * cell_;
    q.src_y = 0;
    q.width = cell_;
    q.height = cell_;
    mv_canvas_draw_image_quads(canvas, &view_, &q, 1, color);
}

// ---- Painter ------------------------------------------------------------------------
//
// `opacity` and `offset` let animations fade and slide a widget subtree
// without the widgets knowing: every color's alpha is multiplied and every
// coordinate moved here.

void Painter::fill(const mv_rect &r, mv_color c) const {
    c = ink(c);
    if (!empty(r) && c.a > 0.0f) {
        const mv_rect a = at(r);
        mv_canvas_fill_rect(canvas, &a, c);
    }
}

void Painter::round(const mv_rect &r, float radius, mv_color c) const {
    c = ink(c);
    if (empty(r) || c.a <= 0.0f) {
        return;
    }
    const mv_corner_radii k{radius, radius, radius, radius};
    const mv_rect a = at(r);
    mv_canvas_fill_rounded_rect(canvas, &a, &k, c);
}

void Painter::bordered(const mv_rect &r, float radius, mv_color fill_color, mv_color border, float width) const {
    if (opacity < 1.0f && fill_color.a >= 1.0f) {
        // Translucent: a border ring under the fill would show through it.
        // Draw the fill blended toward the border at the edge instead.
        round(r, radius, border);
        Painter solid = *this;
        solid.opacity = 1.0f;
        const mv_color under = mix(bg, border, opacity);
        solid.round(inset(r, width, width), std::max(0.0f, radius - width), mix(under, fill_color, opacity));
        return;
    }
    round(r, radius, border);
    round(inset(r, width, width), std::max(0.0f, radius - width), fill_color);
}

void Painter::focus_ring(const mv_rect &r, float radius) const {
    // Two pixels outside the control, then the control is drawn over the
    // middle by the caller (or the ring is drawn hollow over a known fill).
    const mv_rect outer = at(inset(r, -3.0f, -3.0f));
    const mv_rect gap = at(inset(r, -1.0f, -1.0f));
    const mv_corner_radii ko{radius + 3.0f, radius + 3.0f, radius + 3.0f, radius + 3.0f};
    mv_canvas_fill_rounded_rect(canvas, &outer, &ko, ink(theme.focus_ring));
    // Punch out the inner part with the window background so the ring is
    // hollow even for transparent controls.
    const mv_corner_radii kg{radius + 1.0f, radius + 1.0f, radius + 1.0f, radius + 1.0f};
    mv_canvas_fill_rounded_rect(canvas, &gap, &kg, bg);
}

void Painter::shadow(const mv_rect &r, float radius, float blur, mv_point off, mv_color c) const {
    c = ink(c);
    if (c.a <= 0.0f) {
        return;
    }
    const mv_corner_radii k{radius, radius, radius, radius};
    const mv_rect a = at(r);
    mv_canvas_draw_rounded_shadow(canvas, &a, &k, blur, off, c);
}

namespace {

struct GlyphTarget {
    mv_canvas *canvas;
    mv_color color;
};

void draw_glyphs(const mv_image_view *atlas, const mv_image_quad *quads, size_t count, void *userdata) {
    const auto *t = static_cast<const GlyphTarget *>(userdata);
    mv_canvas_draw_image_quads(t->canvas, atlas, quads, count, t->color);
}

} // namespace

void Painter::text(const TextBlock &block, mv_point pos, mv_color color, const mv_rect *clip) const {
    if (block.layout() == nullptr) {
        return;
    }
    color = ink(color);
    if (color.a <= 0.0f) {
        return;
    }
    GlyphTarget t{canvas, color};
    const mv_rect c = clip != nullptr ? intersect(at(*clip), damage) : damage;
    if (empty(c)) {
        return;
    }
    // Whole physical pixels keep glyphs crisp.
    const mv_point snapped{std::round((pos.x + offset.x) * scale) / scale, std::round((pos.y + offset.y) * scale) / scale};
    mv_text_layout_draw(block.layout(), snapped, scale, &c, draw_glyphs, &t);
}

void Painter::icon(Icon i, mv_point center, mv_color color) const {
    const bool small = i == Icon::Check || i == Icon::ChevronDown || i == Icon::ChevronRight ||
                       i == Icon::ChevronLeft || i == Icon::ChevronUp;
    const IconStrip &strip = small ? small_icons : icons;
    strip.draw(canvas, i, mv_point{center.x + offset.x, center.y + offset.y}, scale, ink(color));
}

void Painter::outline(const mv_rect &r, mv_color c, float width) const {
    fill(mv_rect{r.x, r.y, r.width, width}, c);
    fill(mv_rect{r.x, r.y + r.height - width, r.width, width}, c);
    fill(mv_rect{r.x, r.y + width, width, r.height - 2.0f * width}, c);
    fill(mv_rect{r.x + r.width - width, r.y + width, width, r.height - 2.0f * width}, c);
}

} // namespace miyov::ui
