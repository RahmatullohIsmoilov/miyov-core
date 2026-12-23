// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-render: public canvas API. Validates arguments, selects the backend,
// owns the frame state and the clip stack (logical rects snapped to physical
// pixels and intersected with the frame's damage rect) and forwards drawing
// to the active Backend.

#if defined(__linux__)
#include <malloc.h>
#endif
#include "render_impl.hpp"
#include <miyov_abi.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>

namespace miyov::render {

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

bool valid_surface(const mv_surface_desc *s) {
    return miyov::abi::size_ok(s) && s->pixel_width > 0 &&
           s->pixel_height > 0 && s->pixel_width <= kMaxDimension &&
           s->pixel_height <= kMaxDimension && std::isfinite(s->dpi_scale) && s->dpi_scale > 0.0f &&
           s->kind <= MV_SURFACE_COCOA;
}

bool finite_color(const mv_color &c) {
    return std::isfinite(c.r) && std::isfinite(c.g) && std::isfinite(c.b) && std::isfinite(c.a);
}

mv_color clamp_color(const mv_color &c) {
    return mv_color{std::clamp(c.r, 0.0f, 1.0f), std::clamp(c.g, 0.0f, 1.0f),
                    std::clamp(c.b, 0.0f, 1.0f), std::clamp(c.a, 0.0f, 1.0f)};
}

bool valid_rect(const mv_rect *r) {
    return r != nullptr && std::isfinite(r->x) && std::isfinite(r->y) && std::isfinite(r->width) &&
           std::isfinite(r->height) && r->width >= 0.0f && r->height >= 0.0f;
}

bool finite_point(mv_point p) { return std::isfinite(p.x) && std::isfinite(p.y); }

mv_irect intersect(const mv_irect &a, const mv_irect &b) {
    const int32_t x0 = std::max(a.x, b.x);
    const int32_t y0 = std::max(a.y, b.y);
    const int32_t x1 = std::min(a.x + a.width, b.x + b.width);
    const int32_t y1 = std::min(a.y + a.height, b.y + b.height);
    return mv_irect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

int32_t snap(float v) {
    return static_cast<int32_t>(std::lround(std::clamp(v, -1.0e8f, 1.0e8f)));
}

bool clip_empty(const mv_canvas &c) {
    const mv_irect &r = c.clips.back();
    return r.width <= 0 || r.height <= 0;
}

mv_result check_draw(const mv_canvas *canvas) {
    if (canvas == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return canvas->in_frame ? MV_OK : MV_ERROR_INVALID_STATE;
}

mv_corner_radii clamp_radii(const mv_rect &r, const mv_corner_radii &in) {
    const float limit = std::min(r.width, r.height) * 0.5f;
    auto c = [limit](float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, limit) : 0.0f; };
    return mv_corner_radii{c(in.top_left), c(in.top_right), c(in.bottom_right), c(in.bottom_left)};
}

BackendResult create_backend(uint32_t requested, const mv_surface_desc &surface) {
    if (requested == MV_RENDER_BACKEND_AUTO) {
        const std::string forced = get_env("MIYOV_RENDER_BACKEND");
        if (forced == "software") {
            requested = MV_RENDER_BACKEND_SOFTWARE;
        } else if (forced == "vulkan") {
            requested = MV_RENDER_BACKEND_VULKAN;
        } else if (forced == "direct2d") {
            requested = MV_RENDER_BACKEND_DIRECT2D;
        } else if (!forced.empty()) {
            std::fprintf(stderr, "miyov: unknown MIYOV_RENDER_BACKEND '%s', using auto\n",
                         forced.c_str());
        }
    }
    switch (requested) {
    case MV_RENDER_BACKEND_SOFTWARE:
        return create_software_backend(surface);
    case MV_RENDER_BACKEND_DIRECT2D:
        return create_d2d_backend(surface);
    case MV_RENDER_BACKEND_VULKAN:
        return create_vulkan_backend(surface, true);
    case MV_RENDER_BACKEND_METAL:
        return BackendResult{nullptr, MV_ERROR_UNSUPPORTED};
    default:
        break;
    }
    // AUTO: Direct2D on Windows. On Linux, Vulkan when a real GPU is
    // present (render node check, then CPU devices such as lavapipe are
    // rejected); Blend2D otherwise. Both fall back to the CPU path.
    if (surface.kind == MV_SURFACE_WIN32) {
        BackendResult gpu = create_d2d_backend(surface);
        if (gpu.result == MV_OK) {
            return gpu;
        }
    } else if (surface.kind == MV_SURFACE_X11 || surface.kind == MV_SURFACE_WAYLAND) {
        BackendResult gpu = create_vulkan_backend(surface, false);
        if (gpu.result == MV_OK) {
            return gpu;
        }
    }
    return create_software_backend(surface);
}

} // namespace
} // namespace miyov::render

using miyov::render::StopList;

extern "C" {

mv_result mv_render_prewarm(uint32_t backend) {
    if (backend > MV_RENDER_BACKEND_METAL) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (backend == MV_RENDER_BACKEND_AUTO) {
        const std::string forced = miyov::render::get_env("MIYOV_RENDER_BACKEND");
        if (forced == "direct2d") {
            backend = MV_RENDER_BACKEND_DIRECT2D;
        } else if (!forced.empty()) {
            return MV_OK; // another backend forced: nothing to prepare
        }
    }
    // A headless (or other non-native) window gets the software canvas.
    const std::string window_backend = miyov::render::get_env("MIYOV_WINDOW_BACKEND");
    if (!window_backend.empty() && window_backend != "win32") {
        return MV_OK;
    }
    if (backend == MV_RENDER_BACKEND_AUTO || backend == MV_RENDER_BACKEND_DIRECT2D) {
        miyov::render::start_d2d_prewarm(); // Windows only; elsewhere a no-op
    }
    return MV_OK;
}

mv_result mv_canvas_create(const mv_canvas_desc *desc, mv_canvas **out_canvas) {
    if (out_canvas == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    *out_canvas = nullptr;
    mv_canvas_desc given;
    if (!miyov::abi::read(desc, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    desc = &given;
    if (!miyov::render::valid_surface(desc->surface) || desc->backend > MV_RENDER_BACKEND_METAL) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    std::unique_ptr<mv_canvas> canvas(new (std::nothrow) mv_canvas());
    if (!canvas) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    miyov::abi::read(desc->surface, canvas->surface);
    try {
        miyov::render::BackendResult created =
            miyov::render::create_backend(desc->backend, canvas->surface);
        if (created.result != MV_OK) {
            return created.result;
        }
        canvas->backend = std::move(created.backend);
        canvas->clips.reserve(8);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    *out_canvas = canvas.release(); // ownership passes to the caller
    return MV_OK;
}

void mv_canvas_destroy(mv_canvas *canvas) {
    std::unique_ptr<mv_canvas> owner(canvas); // reclaim ownership
}

mv_result mv_canvas_resize(mv_canvas *canvas, const mv_surface_desc *surface) {
    if (canvas == nullptr || !miyov::render::valid_surface(surface)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (canvas->in_frame) {
        return MV_ERROR_INVALID_STATE;
    }
    mv_surface_desc s;
    miyov::abi::read(surface, s);
    const mv_result r = canvas->backend->resize(s);
    if (r == MV_OK) {
        canvas->surface = s;
    }
    return r;
}

uint32_t mv_canvas_backend(const mv_canvas *canvas) {
    return canvas != nullptr ? canvas->backend->kind() : static_cast<uint32_t>(MV_RENDER_BACKEND_AUTO);
}

const char *mv_canvas_backend_description(const mv_canvas *canvas) {
    return canvas != nullptr ? canvas->backend->description() : "none";
}

bool mv_canvas_supports_transparency(const mv_canvas *canvas) {
    return canvas != nullptr && canvas->backend->transparent();
}

mv_result mv_canvas_trim(mv_canvas *canvas) {
    if (canvas == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (canvas->in_frame) {
        return MV_ERROR_INVALID_STATE;
    }
    canvas->backend->trim();
#if defined(__GLIBC__)
    // Freed frame buffers from a maximize stay in the malloc heap (glibc
    // raises its mmap threshold after the first large free); hand them back.
    malloc_trim(0);
#endif
    return MV_OK;
}

mv_result mv_canvas_begin_frame(mv_canvas *canvas, const mv_irect *damage) {
    if (canvas == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (canvas->in_frame) {
        return MV_ERROR_INVALID_STATE;
    }
    const mv_irect full{0, 0, canvas->surface.pixel_width, canvas->surface.pixel_height};
    canvas->frame_damage = damage != nullptr ? miyov::render::intersect(*damage, full) : full;
    const mv_result r = canvas->backend->begin_frame(canvas->frame_damage);
    if (r != MV_OK) {
        return r;
    }
    canvas->clips.clear();
    canvas->clips.push_back(canvas->frame_damage);
    canvas->backend->set_clip(canvas->frame_damage);
    canvas->in_frame = true;
    return MV_OK;
}

mv_result mv_canvas_end_frame(mv_canvas *canvas) {
    if (canvas == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (!canvas->in_frame) {
        return MV_ERROR_INVALID_STATE;
    }
    if (canvas->clips.size() > 1) {
        canvas->clips.resize(1);
        canvas->backend->set_clip(canvas->frame_damage);
    }
    const mv_result passes = miyov::render::run_render_passes(canvas, canvas->frame_damage);
    if (canvas->clips.size() > 1) { // a pass left clips behind
        canvas->clips.resize(1);
        canvas->backend->set_clip(canvas->frame_damage);
    }
    const mv_result presented = canvas->backend->end_frame(canvas->frame_damage);
    canvas->in_frame = false;
    return MV_FAILED(passes) ? passes : presented;
}

mv_result mv_canvas_clear(mv_canvas *canvas, mv_color color) {
    if (const mv_result r = miyov::render::check_draw(canvas); r != MV_OK) {
        return r;
    }
    if (!miyov::render::finite_color(color)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (miyov::render::clip_empty(*canvas)) {
        return MV_OK;
    }
    return canvas->backend->clear(miyov::render::clamp_color(color));
}

mv_result mv_canvas_fill_rect(mv_canvas *canvas, const mv_rect *rect, mv_color color) {
    const mv_corner_radii none{0.0f, 0.0f, 0.0f, 0.0f};
    return mv_canvas_fill_rounded_rect(canvas, rect, &none, color);
}

mv_result mv_canvas_fill_rounded_rect(mv_canvas *canvas, const mv_rect *rect,
                                      const mv_corner_radii *radii, mv_color color) {
    if (canvas == nullptr || !miyov::render::valid_rect(rect) || radii == nullptr ||
        !miyov::render::finite_color(color)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (const mv_result r = miyov::render::check_draw(canvas); r != MV_OK) {
        return r;
    }
    if (miyov::render::clip_empty(*canvas) || rect->width <= 0.0f || rect->height <= 0.0f ||
        color.a <= 0.0f) {
        return MV_OK;
    }
    return canvas->backend->fill_rounded_rect(*rect, miyov::render::clamp_radii(*rect, *radii),
                                              miyov::render::clamp_color(color));
}

mv_result mv_canvas_fill_linear_gradient(mv_canvas *canvas, const mv_rect *rect, mv_point start,
                                         mv_point end, const mv_gradient_stop *stops,
                                         size_t stop_count) {
    if (canvas == nullptr || !miyov::render::valid_rect(rect) || stops == nullptr ||
        stop_count < 2 || stop_count > miyov::render::kMaxGradientStops ||
        !miyov::render::finite_point(start) || !miyov::render::finite_point(end)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    float previous = 0.0f;
    for (size_t i = 0; i < stop_count; ++i) {
        const float o = stops[i].offset;
        if (!std::isfinite(o) || o < 0.0f || o > 1.0f || o < previous ||
            !miyov::render::finite_color(stops[i].color)) {
            return MV_ERROR_INVALID_ARGUMENT;
        }
        previous = o;
    }
    if (const mv_result r = miyov::render::check_draw(canvas); r != MV_OK) {
        return r;
    }
    if (miyov::render::clip_empty(*canvas) || rect->width <= 0.0f || rect->height <= 0.0f) {
        return MV_OK;
    }
    try {
        StopList list(stops, stops + stop_count);
        for (mv_gradient_stop &s : list) {
            s.color = miyov::render::clamp_color(s.color);
        }
        return canvas->backend->fill_linear_gradient(*rect, start, end, list);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
}

mv_result mv_canvas_draw_rounded_shadow(mv_canvas *canvas, const mv_rect *rect,
                                        const mv_corner_radii *radii, float blur_radius,
                                        mv_point offset, mv_color color) {
    if (canvas == nullptr || !miyov::render::valid_rect(rect) || radii == nullptr ||
        !std::isfinite(blur_radius) || blur_radius < 0.0f || blur_radius > 1024.0f ||
        !miyov::render::finite_point(offset) || !miyov::render::finite_color(color)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (const mv_result r = miyov::render::check_draw(canvas); r != MV_OK) {
        return r;
    }
    if (miyov::render::clip_empty(*canvas) || rect->width <= 0.0f || rect->height <= 0.0f ||
        color.a <= 0.0f) {
        return MV_OK;
    }
    return canvas->backend->draw_shadow(*rect, miyov::render::clamp_radii(*rect, *radii),
                                        blur_radius * 0.5f, offset,
                                        miyov::render::clamp_color(color));
}

mv_result mv_canvas_draw_shadow(mv_canvas *canvas, const mv_rect *rect, float blur_radius,
                                mv_point offset, mv_color color) {
    const mv_corner_radii none{0.0f, 0.0f, 0.0f, 0.0f};
    return mv_canvas_draw_rounded_shadow(canvas, rect, &none, blur_radius, offset, color);
}

mv_result mv_canvas_push_clip(mv_canvas *canvas, const mv_rect *rect) {
    if (canvas == nullptr || !miyov::render::valid_rect(rect)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (!canvas->in_frame) {
        return MV_ERROR_INVALID_STATE;
    }
    if (canvas->clips.size() > MV_CANVAS_MAX_CLIP_DEPTH) {
        return MV_ERROR_LIMIT_REACHED;
    }
    const float s = canvas->surface.dpi_scale;
    const int32_t x0 = miyov::render::snap(rect->x * s);
    const int32_t y0 = miyov::render::snap(rect->y * s);
    const int32_t x1 = miyov::render::snap((rect->x + rect->width) * s);
    const int32_t y1 = miyov::render::snap((rect->y + rect->height) * s);
    const mv_irect clip = miyov::render::intersect(
        canvas->clips.back(), mv_irect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)});
    try {
        canvas->clips.push_back(clip);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    canvas->backend->set_clip(clip);
    return MV_OK;
}

mv_result mv_canvas_pop_clip(mv_canvas *canvas) {
    if (canvas == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (!canvas->in_frame || canvas->clips.size() <= 1) {
        return MV_ERROR_INVALID_STATE; // nothing pushed
    }
    canvas->clips.pop_back();
    canvas->backend->set_clip(canvas->clips.back());
    return MV_OK;
}

uint32_t mv_canvas_clip_depth(const mv_canvas *canvas) {
    if (canvas == nullptr || !canvas->in_frame) {
        return 0;
    }
    return static_cast<uint32_t>(canvas->clips.size() - 1);
}

mv_result mv_canvas_draw_image_quads(mv_canvas *canvas, const mv_image_view *image,
                                     const mv_image_quad *quads, size_t count, mv_color color) {
    mv_image_view given;
    if (canvas == nullptr || !miyov::abi::read(image, given) || (quads == nullptr && count > 0) ||
        !miyov::render::finite_color(color)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    image = &given;
    if (image->format > MV_PIXEL_RGBA8_PREMUL ||
        image->width <= 0 || image->height <= 0 || image->width > miyov::render::kMaxDimension ||
        image->height > miyov::render::kMaxDimension || image->pixels == nullptr || image->id == 0) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    const int64_t bpp = image->format == MV_PIXEL_A8 ? 1 : 4;
    if (static_cast<int64_t>(image->stride) < bpp * image->width) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i) {
        const mv_image_quad &q = quads[i];
        if (q.width < 0 || q.height < 0 || q.src_x < 0 || q.src_y < 0 ||
            static_cast<int64_t>(q.src_x) + q.width > image->width ||
            static_cast<int64_t>(q.src_y) + q.height > image->height ||
            std::abs(static_cast<int64_t>(q.dst_x)) > (int64_t{1} << 28) ||
            std::abs(static_cast<int64_t>(q.dst_y)) > (int64_t{1} << 28)) {
            return MV_ERROR_INVALID_ARGUMENT;
        }
    }
    if (const mv_result r = miyov::render::check_draw(canvas); r != MV_OK) {
        return r;
    }
    if (count == 0 || miyov::render::clip_empty(*canvas) || color.a <= 0.0f) {
        return MV_OK;
    }
    return canvas->backend->draw_image_quads(*image, quads, count, miyov::render::clamp_color(color));
}

mv_result mv_canvas_read_pixels(const mv_canvas *canvas, const uint8_t **out_rgba,
                                int32_t *out_width, int32_t *out_height) {
    if (canvas == nullptr || out_rgba == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return canvas->backend->read_pixels(out_rgba, out_width, out_height);
}

} // extern "C"
