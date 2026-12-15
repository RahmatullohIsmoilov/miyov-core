// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-render: public canvas API. Validates arguments, selects the backend,
// owns the frame state and the clip stack (logical rects snapped to physical
// pixels and intersected with the frame's damage rect) and forwards drawing
// to the active Backend.

#if defined(__linux__)
#include <malloc.h>
#endif
#include "render_impl.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>

namespace vexel::render {

std::string get_env(const char *name) {
#if defined(_MSC_VER)
    char *value = nullptr;
    size_t length = 0;
    std::string result;
    if (_dupenv_s(&value, &length, name) == 0 && value != nullptr) {
        result = value;
    }
    std::free(value);
    return result;
#else
    const char *value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

namespace {

constexpr int32_t kMaxDimension = 16384;
constexpr size_t kMaxGradientStops = 64;

bool valid_surface(const vx_surface_desc *s) {
    return s != nullptr && s->struct_size >= sizeof(vx_surface_desc) && s->pixel_width > 0 &&
           s->pixel_height > 0 && s->pixel_width <= kMaxDimension &&
           s->pixel_height <= kMaxDimension && std::isfinite(s->dpi_scale) && s->dpi_scale > 0.0f &&
           s->kind <= VX_SURFACE_COCOA;
}

bool finite_color(const vx_color &c) {
    return std::isfinite(c.r) && std::isfinite(c.g) && std::isfinite(c.b) && std::isfinite(c.a);
}

vx_color clamp_color(const vx_color &c) {
    return vx_color{std::clamp(c.r, 0.0f, 1.0f), std::clamp(c.g, 0.0f, 1.0f),
                    std::clamp(c.b, 0.0f, 1.0f), std::clamp(c.a, 0.0f, 1.0f)};
}

bool valid_rect(const vx_rect *r) {
    return r != nullptr && std::isfinite(r->x) && std::isfinite(r->y) && std::isfinite(r->width) &&
           std::isfinite(r->height) && r->width >= 0.0f && r->height >= 0.0f;
}

bool finite_point(vx_point p) { return std::isfinite(p.x) && std::isfinite(p.y); }

vx_irect intersect(const vx_irect &a, const vx_irect &b) {
    const int32_t x0 = std::max(a.x, b.x);
    const int32_t y0 = std::max(a.y, b.y);
    const int32_t x1 = std::min(a.x + a.width, b.x + b.width);
    const int32_t y1 = std::min(a.y + a.height, b.y + b.height);
    return vx_irect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

int32_t snap(float v) {
    return static_cast<int32_t>(std::lround(std::clamp(v, -1.0e8f, 1.0e8f)));
}

bool clip_empty(const vx_canvas &c) {
    const vx_irect &r = c.clips.back();
    return r.width <= 0 || r.height <= 0;
}

vx_result check_draw(const vx_canvas *canvas) {
    if (canvas == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    return canvas->in_frame ? VX_OK : VX_ERROR_INVALID_STATE;
}

vx_corner_radii clamp_radii(const vx_rect &r, const vx_corner_radii &in) {
    const float limit = std::min(r.width, r.height) * 0.5f;
    auto c = [limit](float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, limit) : 0.0f; };
    return vx_corner_radii{c(in.top_left), c(in.top_right), c(in.bottom_right), c(in.bottom_left)};
}

BackendResult create_backend(uint32_t requested, const vx_surface_desc &surface) {
    if (requested == VX_RENDER_BACKEND_AUTO) {
        const std::string forced = get_env("VEXEL_RENDER_BACKEND");
        if (forced == "software") {
            requested = VX_RENDER_BACKEND_SOFTWARE;
        } else if (forced == "vulkan") {
            requested = VX_RENDER_BACKEND_VULKAN;
        } else if (forced == "direct2d") {
            requested = VX_RENDER_BACKEND_DIRECT2D;
        } else if (!forced.empty()) {
            std::fprintf(stderr, "vexel: unknown VEXEL_RENDER_BACKEND '%s', using auto\n",
                         forced.c_str());
        }
    }
    switch (requested) {
    case VX_RENDER_BACKEND_SOFTWARE:
        return create_software_backend(surface);
    case VX_RENDER_BACKEND_DIRECT2D:
        return create_d2d_backend(surface);
    case VX_RENDER_BACKEND_VULKAN:
        return create_vulkan_backend(surface, true);
    case VX_RENDER_BACKEND_METAL:
        return BackendResult{nullptr, VX_ERROR_UNSUPPORTED};
    default:
        break;
    }
    // AUTO: Direct2D on Windows. On Linux, Vulkan when a real GPU is
    // present (render node check, then CPU devices such as lavapipe are
    // rejected); Blend2D otherwise. Both fall back to the CPU path.
    if (surface.kind == VX_SURFACE_WIN32) {
        BackendResult gpu = create_d2d_backend(surface);
        if (gpu.result == VX_OK) {
            return gpu;
        }
    } else if (surface.kind == VX_SURFACE_X11 || surface.kind == VX_SURFACE_WAYLAND) {
        BackendResult gpu = create_vulkan_backend(surface, false);
        if (gpu.result == VX_OK) {
            return gpu;
        }
    }
    return create_software_backend(surface);
}

} // namespace
} // namespace vexel::render

using vexel::render::StopList;

extern "C" {

vx_result vx_render_prewarm(uint32_t backend) {
    if (backend > VX_RENDER_BACKEND_METAL) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (backend == VX_RENDER_BACKEND_AUTO) {
        const std::string forced = vexel::render::get_env("VEXEL_RENDER_BACKEND");
        if (forced == "direct2d") {
            backend = VX_RENDER_BACKEND_DIRECT2D;
        } else if (!forced.empty()) {
            return VX_OK; // another backend forced: nothing to prepare
        }
    }
    // A headless (or other non-native) window gets the software canvas.
    const std::string window_backend = vexel::render::get_env("VEXEL_WINDOW_BACKEND");
    if (!window_backend.empty() && window_backend != "win32") {
        return VX_OK;
    }
    if (backend == VX_RENDER_BACKEND_AUTO || backend == VX_RENDER_BACKEND_DIRECT2D) {
        vexel::render::start_d2d_prewarm(); // Windows only; elsewhere a no-op
    }
    return VX_OK;
}

vx_result vx_canvas_create(const vx_canvas_desc *desc, vx_canvas **out_canvas) {
    if (out_canvas == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    *out_canvas = nullptr;
    if (desc == nullptr || desc->struct_size < sizeof(vx_canvas_desc) ||
        !vexel::render::valid_surface(&desc->surface) || desc->backend > VX_RENDER_BACKEND_METAL) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    std::unique_ptr<vx_canvas> canvas(new (std::nothrow) vx_canvas());
    if (!canvas) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    canvas->surface = desc->surface;
    canvas->surface.struct_size = sizeof(vx_surface_desc);
    try {
        vexel::render::BackendResult created =
            vexel::render::create_backend(desc->backend, canvas->surface);
        if (created.result != VX_OK) {
            return created.result;
        }
        canvas->backend = std::move(created.backend);
        canvas->clips.reserve(8);
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    *out_canvas = canvas.release(); // ownership passes to the caller
    return VX_OK;
}

void vx_canvas_destroy(vx_canvas *canvas) {
    std::unique_ptr<vx_canvas> owner(canvas); // reclaim ownership
}

vx_result vx_canvas_resize(vx_canvas *canvas, const vx_surface_desc *surface) {
    if (canvas == nullptr || !vexel::render::valid_surface(surface)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (canvas->in_frame) {
        return VX_ERROR_INVALID_STATE;
    }
    vx_surface_desc s = *surface;
    s.struct_size = sizeof(vx_surface_desc);
    const vx_result r = canvas->backend->resize(s);
    if (r == VX_OK) {
        canvas->surface = s;
    }
    return r;
}

uint32_t vx_canvas_backend(const vx_canvas *canvas) {
    return canvas != nullptr ? canvas->backend->kind() : static_cast<uint32_t>(VX_RENDER_BACKEND_AUTO);
}

const char *vx_canvas_backend_description(const vx_canvas *canvas) {
    return canvas != nullptr ? canvas->backend->description() : "none";
}

bool vx_canvas_supports_transparency(const vx_canvas *canvas) {
    return canvas != nullptr && canvas->backend->transparent();
}

vx_result vx_canvas_trim(vx_canvas *canvas) {
    if (canvas == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (canvas->in_frame) {
        return VX_ERROR_INVALID_STATE;
    }
    canvas->backend->trim();
#if defined(__GLIBC__)
    // Freed frame buffers from a maximize stay in the malloc heap (glibc
    // raises its mmap threshold after the first large free); hand them back.
    malloc_trim(0);
#endif
    return VX_OK;
}

vx_result vx_canvas_begin_frame(vx_canvas *canvas, const vx_irect *damage) {
    if (canvas == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (canvas->in_frame) {
        return VX_ERROR_INVALID_STATE;
    }
    const vx_irect full{0, 0, canvas->surface.pixel_width, canvas->surface.pixel_height};
    canvas->frame_damage = damage != nullptr ? vexel::render::intersect(*damage, full) : full;
    const vx_result r = canvas->backend->begin_frame(canvas->frame_damage);
    if (r != VX_OK) {
        return r;
    }
    canvas->clips.clear();
    canvas->clips.push_back(canvas->frame_damage);
    canvas->backend->set_clip(canvas->frame_damage);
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
    if (canvas->clips.size() > 1) {
        canvas->clips.resize(1);
        canvas->backend->set_clip(canvas->frame_damage);
    }
    const vx_result passes = vexel::render::run_render_passes(canvas, canvas->frame_damage);
    if (canvas->clips.size() > 1) { // a pass left clips behind
        canvas->clips.resize(1);
        canvas->backend->set_clip(canvas->frame_damage);
    }
    const vx_result presented = canvas->backend->end_frame(canvas->frame_damage);
    canvas->in_frame = false;
    return VX_FAILED(passes) ? passes : presented;
}

vx_result vx_canvas_clear(vx_canvas *canvas, vx_color color) {
    if (const vx_result r = vexel::render::check_draw(canvas); r != VX_OK) {
        return r;
    }
    if (!vexel::render::finite_color(color)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (vexel::render::clip_empty(*canvas)) {
        return VX_OK;
    }
    return canvas->backend->clear(vexel::render::clamp_color(color));
}

vx_result vx_canvas_fill_rect(vx_canvas *canvas, const vx_rect *rect, vx_color color) {
    const vx_corner_radii none{0.0f, 0.0f, 0.0f, 0.0f};
    return vx_canvas_fill_rounded_rect(canvas, rect, &none, color);
}

vx_result vx_canvas_fill_rounded_rect(vx_canvas *canvas, const vx_rect *rect,
                                      const vx_corner_radii *radii, vx_color color) {
    if (canvas == nullptr || !vexel::render::valid_rect(rect) || radii == nullptr ||
        !vexel::render::finite_color(color)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (const vx_result r = vexel::render::check_draw(canvas); r != VX_OK) {
        return r;
    }
    if (vexel::render::clip_empty(*canvas) || rect->width <= 0.0f || rect->height <= 0.0f ||
        color.a <= 0.0f) {
        return VX_OK;
    }
    return canvas->backend->fill_rounded_rect(*rect, vexel::render::clamp_radii(*rect, *radii),
                                              vexel::render::clamp_color(color));
}

vx_result vx_canvas_fill_linear_gradient(vx_canvas *canvas, const vx_rect *rect, vx_point start,
                                         vx_point end, const vx_gradient_stop *stops,
                                         size_t stop_count) {
    if (canvas == nullptr || !vexel::render::valid_rect(rect) || stops == nullptr ||
        stop_count < 2 || stop_count > vexel::render::kMaxGradientStops ||
        !vexel::render::finite_point(start) || !vexel::render::finite_point(end)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    float previous = 0.0f;
    for (size_t i = 0; i < stop_count; ++i) {
        const float o = stops[i].offset;
        if (!std::isfinite(o) || o < 0.0f || o > 1.0f || o < previous ||
            !vexel::render::finite_color(stops[i].color)) {
            return VX_ERROR_INVALID_ARGUMENT;
        }
        previous = o;
    }
    if (const vx_result r = vexel::render::check_draw(canvas); r != VX_OK) {
        return r;
    }
    if (vexel::render::clip_empty(*canvas) || rect->width <= 0.0f || rect->height <= 0.0f) {
        return VX_OK;
    }
    try {
        StopList list(stops, stops + stop_count);
        for (vx_gradient_stop &s : list) {
            s.color = vexel::render::clamp_color(s.color);
        }
        return canvas->backend->fill_linear_gradient(*rect, start, end, list);
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
}

vx_result vx_canvas_draw_rounded_shadow(vx_canvas *canvas, const vx_rect *rect,
                                        const vx_corner_radii *radii, float blur_radius,
                                        vx_point offset, vx_color color) {
    if (canvas == nullptr || !vexel::render::valid_rect(rect) || radii == nullptr ||
        !std::isfinite(blur_radius) || blur_radius < 0.0f || blur_radius > 1024.0f ||
        !vexel::render::finite_point(offset) || !vexel::render::finite_color(color)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (const vx_result r = vexel::render::check_draw(canvas); r != VX_OK) {
        return r;
    }
    if (vexel::render::clip_empty(*canvas) || rect->width <= 0.0f || rect->height <= 0.0f ||
        color.a <= 0.0f) {
        return VX_OK;
    }
    return canvas->backend->draw_shadow(*rect, vexel::render::clamp_radii(*rect, *radii),
                                        blur_radius * 0.5f, offset,
                                        vexel::render::clamp_color(color));
}

vx_result vx_canvas_draw_shadow(vx_canvas *canvas, const vx_rect *rect, float blur_radius,
                                vx_point offset, vx_color color) {
    const vx_corner_radii none{0.0f, 0.0f, 0.0f, 0.0f};
    return vx_canvas_draw_rounded_shadow(canvas, rect, &none, blur_radius, offset, color);
}

vx_result vx_canvas_push_clip(vx_canvas *canvas, const vx_rect *rect) {
    if (canvas == nullptr || !vexel::render::valid_rect(rect)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (!canvas->in_frame) {
        return VX_ERROR_INVALID_STATE;
    }
    if (canvas->clips.size() > VX_CANVAS_MAX_CLIP_DEPTH) {
        return VX_ERROR_LIMIT_REACHED;
    }
    const float s = canvas->surface.dpi_scale;
    const int32_t x0 = vexel::render::snap(rect->x * s);
    const int32_t y0 = vexel::render::snap(rect->y * s);
    const int32_t x1 = vexel::render::snap((rect->x + rect->width) * s);
    const int32_t y1 = vexel::render::snap((rect->y + rect->height) * s);
    const vx_irect clip = vexel::render::intersect(
        canvas->clips.back(), vx_irect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)});
    try {
        canvas->clips.push_back(clip);
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    canvas->backend->set_clip(clip);
    return VX_OK;
}

vx_result vx_canvas_pop_clip(vx_canvas *canvas) {
    if (canvas == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (!canvas->in_frame || canvas->clips.size() <= 1) {
        return VX_ERROR_INVALID_STATE; // nothing pushed
    }
    canvas->clips.pop_back();
    canvas->backend->set_clip(canvas->clips.back());
    return VX_OK;
}

uint32_t vx_canvas_clip_depth(const vx_canvas *canvas) {
    if (canvas == nullptr || !canvas->in_frame) {
        return 0;
    }
    return static_cast<uint32_t>(canvas->clips.size() - 1);
}

vx_result vx_canvas_draw_image_quads(vx_canvas *canvas, const vx_image_view *image,
                                     const vx_image_quad *quads, size_t count, vx_color color) {
    if (canvas == nullptr || image == nullptr || (quads == nullptr && count > 0) ||
        !vexel::render::finite_color(color)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (image->struct_size < sizeof(vx_image_view) || image->format > VX_PIXEL_RGBA8_PREMUL ||
        image->width <= 0 || image->height <= 0 || image->width > vexel::render::kMaxDimension ||
        image->height > vexel::render::kMaxDimension || image->pixels == nullptr || image->id == 0) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    const int64_t bpp = image->format == VX_PIXEL_A8 ? 1 : 4;
    if (static_cast<int64_t>(image->stride) < bpp * image->width) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i) {
        const vx_image_quad &q = quads[i];
        if (q.width < 0 || q.height < 0 || q.src_x < 0 || q.src_y < 0 ||
            static_cast<int64_t>(q.src_x) + q.width > image->width ||
            static_cast<int64_t>(q.src_y) + q.height > image->height ||
            std::abs(static_cast<int64_t>(q.dst_x)) > (int64_t{1} << 28) ||
            std::abs(static_cast<int64_t>(q.dst_y)) > (int64_t{1} << 28)) {
            return VX_ERROR_INVALID_ARGUMENT;
        }
    }
    if (const vx_result r = vexel::render::check_draw(canvas); r != VX_OK) {
        return r;
    }
    if (count == 0 || vexel::render::clip_empty(*canvas) || color.a <= 0.0f) {
        return VX_OK;
    }
    return canvas->backend->draw_image_quads(*image, quads, count, vexel::render::clamp_color(color));
}

vx_result vx_canvas_read_pixels(const vx_canvas *canvas, const uint8_t **out_rgba,
                                int32_t *out_width, int32_t *out_height) {
    if (canvas == nullptr || out_rgba == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    return canvas->backend->read_pixels(out_rgba, out_width, out_height);
}

} // extern "C"
