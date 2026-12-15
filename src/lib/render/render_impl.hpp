// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Private to vexel-render. Never include from other modules or src/framework.
//
// canvas.cpp validates the public API, owns the clip stack and converts
// logical clips to physical pixel rects; a Backend draws and presents:
//   backend_software.cpp  Blend2D CPU raster + X11 / Wayland shm / GDI present
//   backend_d2d.cpp       Direct2D 1.1 + DXGI flip model (Windows)
//   backend_vulkan.cpp    Vulkan SDF pipeline (Linux)

#pragma once

#include "vexel/render.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vexel::render {

// Gradient stops after validation: offsets ascending and within 0..1.
using StopList = std::vector<vx_gradient_stop>;

class Backend {
  public:
    Backend() = default;
    Backend(const Backend &) = delete;
    Backend &operator=(const Backend &) = delete;
    virtual ~Backend() = default;

    virtual uint32_t kind() const = 0; // enum vx_render_backend
    virtual const char *description() const = 0;
    virtual bool transparent() const { return false; }
    // Contents are undefined afterwards; the caller repaints everything.
    virtual vx_result resize(const vx_surface_desc &surface) = 0;
    virtual vx_result begin_frame(const vx_irect &damage) = 0;
    // Present `damage` (physical pixels).
    virtual vx_result end_frame(const vx_irect &damage) = 0;

    // Drawing. Geometry is logical; `scale` converts to physical pixels.
    // Every call is clipped to the rect last passed to set_clip().
    virtual void set_clip(const vx_irect &physical) = 0;
    virtual vx_result clear(const vx_color &color) = 0;
    // radii already clamped; all zero means a plain rectangle.
    virtual vx_result fill_rounded_rect(const vx_rect &rect, const vx_corner_radii &radii,
                                        const vx_color &color) = 0;
    virtual vx_result fill_linear_gradient(const vx_rect &rect, vx_point start, vx_point end,
                                           const StopList &stops) = 0;
    virtual vx_result draw_shadow(const vx_rect &rect, const vx_corner_radii &radii, float sigma,
                                  vx_point offset, const vx_color &color) = 0;

    // Physical-pixel image blocks (glyph atlas pages). Quads are validated
    // against the image bounds; color is clamped, straight alpha.
    virtual vx_result draw_image_quads(const vx_image_view &image, const vx_image_quad *quads,
                                       size_t count, const vx_color &color) {
        (void)image;
        (void)quads;
        (void)count;
        (void)color;
        return VX_ERROR_UNSUPPORTED;
    }

    // Drop memory kept only to speed up later frames (caches, driver staging
    // memory). The presented image and the frame contents stay valid.
    virtual void trim() {}

    virtual vx_result read_pixels(const uint8_t **out_rgba, int32_t *out_width, int32_t *out_height) {
        (void)out_rgba;
        (void)out_width;
        (void)out_height;
        return VX_ERROR_UNSUPPORTED;
    }
};

struct BackendResult {
    std::unique_ptr<Backend> backend;
    vx_result result = VX_ERROR_UNSUPPORTED;
};

// Each factory returns VX_ERROR_UNSUPPORTED when the backend is not compiled
// in or cannot drive this surface kind, so AUTO can fall through.
BackendResult create_software_backend(const vx_surface_desc &surface);
BackendResult create_d2d_backend(const vx_surface_desc &surface);
void start_d2d_prewarm(); // vx_render_prewarm; no-op off Windows
// allow_cpu_device: accept CPU implementations (lavapipe/llvmpipe/SwiftShader).
BackendResult create_vulkan_backend(const vx_surface_desc &surface, bool allow_cpu_device);

// Runs every registered render pass in `order`. Defined in render_pass.cpp.
vx_result run_render_passes(vx_canvas *canvas, const vx_irect &damage);

std::string get_env(const char *name);

} // namespace vexel::render

struct vx_canvas {
    std::unique_ptr<vexel::render::Backend> backend;
    vx_surface_desc surface{};
    bool in_frame = false;
    vx_irect frame_damage{0, 0, 0, 0};
    std::vector<vx_irect> clips; // [0] = damage; physical pixels
};
