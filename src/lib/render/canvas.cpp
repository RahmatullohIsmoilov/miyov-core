// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-render: canvas lifecycle and the Phase 0 CPU (software) backend.
// Direct2D and Vulkan/Blend2D backends replace the pixel loops in Phase 1;
// the frame, damage and clip-stack contract stays the same.

#include "render_impl.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <new>

namespace {

constexpr int32_t kMaxDimension = 16384;

bool valid_surface(const vx_surface_desc *s) {
    return s != nullptr && s->struct_size >= sizeof(vx_surface_desc) && s->pixel_width > 0 &&
           s->pixel_height > 0 && s->pixel_width <= kMaxDimension &&
           s->pixel_height <= kMaxDimension && s->dpi_scale > 0.0f;
}

vx_result allocate(vx_canvas &c, const vx_surface_desc &s) {
    try {
        c.pixels.assign(static_cast<size_t>(s.pixel_width) * static_cast<size_t>(s.pixel_height) * 4U,
                        0U);
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    c.surface = s;
    c.surface.struct_size = sizeof(vx_surface_desc);
    return VX_OK;
}

vx_irect intersect(const vx_irect &a, const vx_irect &b) {
    const int32_t x0 = std::max(a.x, b.x);
    const int32_t y0 = std::max(a.y, b.y);
    const int32_t x1 = std::min(a.x + a.width, b.x + b.width);
    const int32_t y1 = std::min(a.y + a.height, b.y + b.height);
    return vx_irect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

vx_irect full_surface(const vx_canvas &c) {
    return vx_irect{0, 0, c.surface.pixel_width, c.surface.pixel_height};
}

vx_irect current_clip(const vx_canvas &c) {
    return c.clip_stack.empty() ? c.frame_damage : c.clip_stack.back();
}

vx_irect to_physical(const vx_canvas &c, const vx_rect &r) {
    const float s = c.surface.dpi_scale;
    const auto x0 = static_cast<int32_t>(std::floor(r.x * s));
    const auto y0 = static_cast<int32_t>(std::floor(r.y * s));
    const auto x1 = static_cast<int32_t>(std::ceil((r.x + r.width) * s));
    const auto y1 = static_cast<int32_t>(std::ceil((r.y + r.height) * s));
    return vx_irect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

uint8_t to_byte(float v) {
    return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}

// Source-over blend of straight-alpha `color` into the pixel at `px`.
void blend(uint8_t *px, const vx_color &color) {
    const float a = std::clamp(color.a, 0.0f, 1.0f);
    const float inv = 1.0f - a;
    const float dst_a = static_cast<float>(px[3]) / 255.0f;
    const float out_a = a + dst_a * inv;
    auto channel = [&](float src, uint8_t dst) {
        if (out_a <= 0.0f) {
            return 0.0f;
        }
        return (src * a + (static_cast<float>(dst) / 255.0f) * dst_a * inv) / out_a;
    };
    px[0] = to_byte(channel(color.r, px[0]));
    px[1] = to_byte(channel(color.g, px[1]));
    px[2] = to_byte(channel(color.b, px[2]));
    px[3] = to_byte(out_a);
}

bool valid_color(const vx_color &c) {
    return std::isfinite(c.r) && std::isfinite(c.g) && std::isfinite(c.b) && std::isfinite(c.a);
}

bool valid_rect(const vx_rect *r) {
    return r != nullptr && std::isfinite(r->x) && std::isfinite(r->y) && std::isfinite(r->width) &&
           std::isfinite(r->height) && r->width >= 0.0f && r->height >= 0.0f;
}

// Calls fn(x, y, pixel*) for each physical pixel in `area` clipped to the
// current clip.
template <typename Fn> void for_each_pixel(vx_canvas &c, const vx_irect &area, Fn &&fn) {
    const vx_irect r = intersect(area, current_clip(c));
    const auto stride = static_cast<size_t>(c.surface.pixel_width) * 4U;
    for (int32_t y = r.y; y < r.y + r.height; ++y) {
        uint8_t *row = c.pixels.data() + static_cast<size_t>(y) * stride;
        for (int32_t x = r.x; x < r.x + r.width; ++x) {
            fn(x, y, row + static_cast<size_t>(x) * 4U);
        }
    }
}

} // namespace

extern "C" {

vx_result vx_canvas_create(const vx_canvas_desc *desc, vx_canvas **out_canvas) {
    if (out_canvas == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    *out_canvas = nullptr;
    if (desc == nullptr || desc->struct_size < sizeof(vx_canvas_desc) ||
        !valid_surface(&desc->surface)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->backend != VX_RENDER_BACKEND_AUTO && desc->backend != VX_RENDER_BACKEND_SOFTWARE) {
        return VX_ERROR_UNSUPPORTED; // GPU backends land in Phase 1
    }
    std::unique_ptr<vx_canvas> canvas(new (std::nothrow) vx_canvas());
    if (!canvas) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    canvas->backend = VX_RENDER_BACKEND_SOFTWARE;
    if (const vx_result r = allocate(*canvas, desc->surface); r != VX_OK) {
        return r;
    }
    *out_canvas = canvas.release(); // ownership passes to the caller
    return VX_OK;
}

void vx_canvas_destroy(vx_canvas *canvas) {
    std::unique_ptr<vx_canvas> owner(canvas); // reclaim ownership
}

vx_result vx_canvas_resize(vx_canvas *canvas, const vx_surface_desc *surface) {
    if (canvas == nullptr || !valid_surface(surface)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (canvas->in_frame) {
        return VX_ERROR_INVALID_STATE;
    }
    return allocate(*canvas, *surface);
}

uint32_t vx_canvas_backend(const vx_canvas *canvas) {
    return canvas != nullptr ? canvas->backend : static_cast<uint32_t>(VX_RENDER_BACKEND_AUTO);
}

vx_result vx_canvas_begin_frame(vx_canvas *canvas, const vx_irect *damage) {
    if (canvas == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (canvas->in_frame) {
        return VX_ERROR_INVALID_STATE;
    }
    const vx_irect full = full_surface(*canvas);
    canvas->frame_damage = damage != nullptr ? intersect(*damage, full) : full;
    canvas->clip_stack.clear();
    canvas->in_frame = true;
    return VX_OK;
}

vx_result vx_canvas_end_frame(vx_canvas *canvas) {
    if (canvas == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (!canvas->in_frame) {
        return VX_ERROR_INVALID_STATE;
    }
    canvas->clip_stack.clear();
    const vx_result r = vexel::render::run_render_passes(canvas, canvas->frame_damage);
    canvas->in_frame = false;
    return r; // software backend: framebuffer is the presented image
}

vx_result vx_canvas_clear(vx_canvas *canvas, vx_color color) {
    if (canvas == nullptr || !valid_color(color)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (!canvas->in_frame) {
        return VX_ERROR_INVALID_STATE;
    }
    const uint8_t rgba[4] = {to_byte(color.r), to_byte(color.g), to_byte(color.b), to_byte(color.a)};
    for_each_pixel(*canvas, full_surface(*canvas), [&](int32_t, int32_t, uint8_t *px) {
        std::copy(rgba, rgba + 4, px);
    });
    return VX_OK;
}

vx_result vx_canvas_fill_rect(vx_canvas *canvas, const vx_rect *rect, vx_color color) {
    if (canvas == nullptr || !valid_rect(rect) || !valid_color(color)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (!canvas->in_frame) {
        return VX_ERROR_INVALID_STATE;
    }
    for_each_pixel(*canvas, to_physical(*canvas, *rect),
                   [&](int32_t, int32_t, uint8_t *px) { blend(px, color); });
    return VX_OK;
}

vx_result vx_canvas_fill_rounded_rect(vx_canvas *canvas, const vx_rect *rect,
                                      const vx_corner_radii *radii, vx_color color) {
    if (canvas == nullptr || !valid_rect(rect) || radii == nullptr || !valid_color(color)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (!canvas->in_frame) {
        return VX_ERROR_INVALID_STATE;
    }
    // Phase 0: aliased per-pixel coverage test at pixel centers.
    const float s = canvas->surface.dpi_scale;
    const float x0 = rect->x * s;
    const float y0 = rect->y * s;
    const float x1 = (rect->x + rect->width) * s;
    const float y1 = (rect->y + rect->height) * s;
    const float max_r = std::min(x1 - x0, y1 - y0) * 0.5f;
    const float tl = std::clamp(radii->top_left * s, 0.0f, max_r);
    const float tr = std::clamp(radii->top_right * s, 0.0f, max_r);
    const float br = std::clamp(radii->bottom_right * s, 0.0f, max_r);
    const float bl = std::clamp(radii->bottom_left * s, 0.0f, max_r);

    auto inside_corner = [](float px, float py, float cx, float cy, float r) {
        const float dx = px - cx;
        const float dy = py - cy;
        return dx * dx + dy * dy <= r * r;
    };

    for_each_pixel(*canvas, to_physical(*canvas, *rect), [&](int32_t x, int32_t y, uint8_t *px) {
        const float fx = static_cast<float>(x) + 0.5f;
        const float fy = static_cast<float>(y) + 0.5f;
        if (fx < x0 + tl && fy < y0 + tl && !inside_corner(fx, fy, x0 + tl, y0 + tl, tl)) {
            return;
        }
        if (fx > x1 - tr && fy < y0 + tr && !inside_corner(fx, fy, x1 - tr, y0 + tr, tr)) {
            return;
        }
        if (fx > x1 - br && fy > y1 - br && !inside_corner(fx, fy, x1 - br, y1 - br, br)) {
            return;
        }
        if (fx < x0 + bl && fy > y1 - bl && !inside_corner(fx, fy, x0 + bl, y1 - bl, bl)) {
            return;
        }
        blend(px, color);
    });
    return VX_OK;
}

vx_result vx_canvas_fill_linear_gradient(vx_canvas *canvas, const vx_rect *rect, vx_point start,
                                         vx_point end, const vx_gradient_stop *stops,
                                         size_t stop_count) {
    (void)start;
    (void)end;
    if (canvas == nullptr || !valid_rect(rect) || stops == nullptr || stop_count < 2) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    return VX_ERROR_NOT_IMPLEMENTED; // Phase 1
}

vx_result vx_canvas_draw_shadow(vx_canvas *canvas, const vx_rect *rect, float blur_radius,
                                vx_point offset, vx_color color) {
    (void)offset;
    (void)color;
    if (canvas == nullptr || !valid_rect(rect) || blur_radius < 0.0f) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    return VX_ERROR_NOT_IMPLEMENTED; // Phase 1
}

vx_result vx_canvas_push_clip(vx_canvas *canvas, const vx_rect *rect) {
    if (canvas == nullptr || !valid_rect(rect)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (!canvas->in_frame) {
        return VX_ERROR_INVALID_STATE;
    }
    try {
        canvas->clip_stack.push_back(intersect(to_physical(*canvas, *rect), current_clip(*canvas)));
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    return VX_OK;
}

vx_result vx_canvas_pop_clip(vx_canvas *canvas) {
    if (canvas == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (!canvas->in_frame || canvas->clip_stack.empty()) {
        return VX_ERROR_INVALID_STATE;
    }
    canvas->clip_stack.pop_back();
    return VX_OK;
}

vx_result vx_canvas_read_pixels(const vx_canvas *canvas, const uint8_t **out_rgba,
                                int32_t *out_width, int32_t *out_height) {
    if (canvas == nullptr || out_rgba == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (canvas->backend != VX_RENDER_BACKEND_SOFTWARE) {
        return VX_ERROR_UNSUPPORTED;
    }
    *out_rgba = canvas->pixels.data();
    if (out_width != nullptr) {
        *out_width = canvas->surface.pixel_width;
    }
    if (out_height != nullptr) {
        *out_height = canvas->surface.pixel_height;
    }
    return VX_OK;
}

} // extern "C"
