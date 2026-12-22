// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Private to miyov-render. Never include from other modules or src/framework.
//
// canvas.cpp validates the public API, owns the clip stack and converts
// logical clips to physical pixel rects; a Backend draws and presents:
//   backend_software.cpp  Blend2D CPU raster + X11 / Wayland shm / GDI present
//   backend_d2d.cpp       Direct2D 1.1 + DXGI flip model (Windows)
//   backend_vulkan.cpp    Vulkan SDF pipeline (Linux)

#pragma once

#include "miyov/render.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace miyov::render {

// Gradient stops after validation: offsets ascending and within 0..1.
using StopList = std::vector<mv_gradient_stop>;

class Backend {
  public:
    Backend() = default;
    Backend(const Backend &) = delete;
    Backend &operator=(const Backend &) = delete;
    virtual ~Backend() = default;

    virtual uint32_t kind() const = 0; // enum mv_render_backend
    virtual const char *description() const = 0;
    virtual bool transparent() const { return false; }
    // Contents are undefined afterwards; the caller repaints everything.
    virtual mv_result resize(const mv_surface_desc &surface) = 0;
    virtual mv_result begin_frame(const mv_irect &damage) = 0;
    // Present `damage` (physical pixels).
    virtual mv_result end_frame(const mv_irect &damage) = 0;

    // Drawing. Geometry is logical; `scale` converts to physical pixels.
    // Every call is clipped to the rect last passed to set_clip().
    virtual void set_clip(const mv_irect &physical) = 0;
    virtual mv_result clear(const mv_color &color) = 0;
    // radii already clamped; all zero means a plain rectangle.
    virtual mv_result fill_rounded_rect(const mv_rect &rect, const mv_corner_radii &radii,
                                        const mv_color &color) = 0;
    virtual mv_result fill_linear_gradient(const mv_rect &rect, mv_point start, mv_point end,
                                           const StopList &stops) = 0;
    virtual mv_result draw_shadow(const mv_rect &rect, const mv_corner_radii &radii, float sigma,
                                  mv_point offset, const mv_color &color) = 0;

    // Physical-pixel image blocks (glyph atlas pages). Quads are validated
    // against the image bounds; color is clamped, straight alpha.
    virtual mv_result draw_image_quads(const mv_image_view &image, const mv_image_quad *quads,
                                       size_t count, const mv_color &color) {
        (void)image;
        (void)quads;
        (void)count;
        (void)color;
        return MV_ERROR_UNSUPPORTED;
    }

    // Drop memory kept only to speed up later frames (caches, driver staging
    // memory). The presented image and the frame contents stay valid.
    virtual void trim() {}

    virtual mv_result read_pixels(const uint8_t **out_rgba, int32_t *out_width, int32_t *out_height) {
        (void)out_rgba;
        (void)out_width;
        (void)out_height;
        return MV_ERROR_UNSUPPORTED;
    }
};

struct BackendResult {
    std::unique_ptr<Backend> backend;
    mv_result result = MV_ERROR_UNSUPPORTED;
};

// Each factory returns MV_ERROR_UNSUPPORTED when the backend is not compiled
// in or cannot drive this surface kind, so AUTO can fall through.
BackendResult create_software_backend(const mv_surface_desc &surface);
BackendResult create_d2d_backend(const mv_surface_desc &surface);
void start_d2d_prewarm(); // mv_render_prewarm; no-op off Windows
// allow_cpu_device: accept CPU implementations (lavapipe/llvmpipe/SwiftShader).
BackendResult create_vulkan_backend(const mv_surface_desc &surface, bool allow_cpu_device);

// Runs every registered render pass in `order`. Defined in render_pass.cpp.
mv_result run_render_passes(mv_canvas *canvas, const mv_irect &damage);

std::string get_env(const char *name);

} // namespace miyov::render

struct mv_canvas {
    std::unique_ptr<miyov::render::Backend> backend;
    mv_surface_desc surface{};
    bool in_frame = false;
    mv_irect frame_damage{0, 0, 0, 0};
    std::vector<mv_irect> clips; // [0] = damage; physical pixels
};
