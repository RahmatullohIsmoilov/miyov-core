/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The VexelUI Authors
 *
 * vexel/render.h -- Layer 1 2D canvas (vexel-render).
 *
 * The canvas draws onto a vx_surface_desc, so vexel-render never links
 * vexel-window. PHASE 0 PLACEHOLDER: Phase 0 ships a minimal CPU (headless) backend that supports
 * clear and solid rectangles only. Direct2D and Vulkan/Blend2D backends with
 * rounded rects, gradients, shadows and clip stacks arrive in Phase 1 behind
 * this same interface; until then those calls return VX_ERROR_NOT_IMPLEMENTED.
 */
#ifndef VEXEL_RENDER_H
#define VEXEL_RENDER_H

#include "vexel/base.h"

#if defined(VX_STATIC)
#  define VX_RENDER_API
#elif defined(VX_BUILDING_RENDER)
#  define VX_RENDER_API VX_DLL_EXPORT
#else
#  define VX_RENDER_API VX_DLL_IMPORT
#endif

/* Opaque canvas handle bound to one surface. */
typedef struct vx_canvas vx_canvas;

/* PHASE 0 PLACEHOLDER: only AUTO/SOFTWARE work in Phase 0; the GPU backends
 * return VX_ERROR_UNSUPPORTED until Phase 1. */
enum vx_render_backend {
    VX_RENDER_BACKEND_AUTO = 0,
    VX_RENDER_BACKEND_SOFTWARE = 1,
    VX_RENDER_BACKEND_DIRECT2D = 2,
    VX_RENDER_BACKEND_VULKAN = 3,
    VX_RENDER_BACKEND_METAL = 4
};

typedef struct vx_canvas_desc {
    uint32_t struct_size; /* sizeof(vx_canvas_desc) */
    uint32_t backend;     /* enum vx_render_backend */
    vx_surface_desc surface;
} vx_canvas_desc;

typedef struct vx_corner_radii {
    float top_left;
    float top_right;
    float bottom_right;
    float bottom_left;
} vx_corner_radii;

typedef struct vx_gradient_stop {
    float offset; /* 0..1 */
    vx_color color;
} vx_gradient_stop;

VX_EXTERN_C_BEGIN

VX_RENDER_API vx_result vx_canvas_create(const vx_canvas_desc *desc,
                                         vx_canvas **out_canvas);
VX_RENDER_API void vx_canvas_destroy(vx_canvas *canvas);

/* Recreate backing storage after a resize or DPI change. */
VX_RENDER_API vx_result vx_canvas_resize(vx_canvas *canvas,
                                         const vx_surface_desc *surface);

VX_RENDER_API uint32_t vx_canvas_backend(const vx_canvas *canvas);

/*
 * Begin a frame. Drawing is clipped to `damage` (physical pixels; NULL means
 * the whole surface). Must be paired with vx_canvas_end_frame().
 */
VX_RENDER_API vx_result vx_canvas_begin_frame(vx_canvas *canvas,
                                              const vx_irect *damage);

/* Runs registered render passes (see vx_register_render_pass), presents. */
VX_RENDER_API vx_result vx_canvas_end_frame(vx_canvas *canvas);

VX_RENDER_API vx_result vx_canvas_clear(vx_canvas *canvas, vx_color color);
VX_RENDER_API vx_result vx_canvas_fill_rect(vx_canvas *canvas,
                                            const vx_rect *rect,
                                            vx_color color);
/* PHASE 0 PLACEHOLDER: returns VX_ERROR_NOT_IMPLEMENTED until Phase 1. */
VX_RENDER_API vx_result vx_canvas_fill_rounded_rect(
    vx_canvas *canvas, const vx_rect *rect, const vx_corner_radii *radii,
    vx_color color);
/* PHASE 0 PLACEHOLDER: returns VX_ERROR_NOT_IMPLEMENTED until Phase 1. */
VX_RENDER_API vx_result vx_canvas_fill_linear_gradient(
    vx_canvas *canvas, const vx_rect *rect, vx_point start, vx_point end,
    const vx_gradient_stop *stops, size_t stop_count);
/* PHASE 0 PLACEHOLDER: returns VX_ERROR_NOT_IMPLEMENTED until Phase 1. */
VX_RENDER_API vx_result vx_canvas_draw_shadow(vx_canvas *canvas,
                                              const vx_rect *rect,
                                              float blur_radius,
                                              vx_point offset, vx_color color);

/* Clip stack, logical pixels.
 * PHASE 0 PLACEHOLDER: returns VX_ERROR_NOT_IMPLEMENTED until Phase 1. */
VX_RENDER_API vx_result vx_canvas_push_clip(vx_canvas *canvas,
                                            const vx_rect *rect);
VX_RENDER_API vx_result vx_canvas_pop_clip(vx_canvas *canvas);

/*
 * Read back the CPU framebuffer (software backend only): tightly packed
 * RGBA8, row stride = width * 4. Pointer valid until the next resize/destroy.
 */
VX_RENDER_API vx_result vx_canvas_read_pixels(const vx_canvas *canvas,
                                              const uint8_t **out_rgba,
                                              int32_t *out_width,
                                              int32_t *out_height);

VX_EXTERN_C_END

#endif /* VEXEL_RENDER_H */
