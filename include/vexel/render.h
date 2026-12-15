/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The VexelUI Authors
 *
 * vexel/render.h -- Layer 1 2D canvas (vexel-render).
 *
 * The canvas draws onto a vx_surface_desc, so vexel-render never links
 * vexel-window. Backends:
 *
 *   DIRECT2D : Windows. Direct2D 1.1 on a D3D11 device (hardware, WARP
 *              fallback), DXGI flip-model swap chain, Present1 dirty rects.
 *              Transparent windows use a DirectComposition swap chain.
 *   VULKAN   : Linux (X11 and Wayland surfaces). Analytic SDF shapes in one
 *              instanced pipeline. AUTO picks it when a hardware GPU with
 *              a Vulkan driver is present; it never picks a CPU driver
 *              (lavapipe, llvmpipe, SwiftShader), which holds 17-21 MB of
 *              private memory before drawing and is slower than Blend2D.
 *   SOFTWARE : Blend2D CPU rasterizer. AUTO on Linux without a hardware
 *              GPU, e.g. VMs (presenting through X11 XPutImage or Wayland
 *              wl_shm), and for headless surfaces,
 *              and the Windows fallback when Direct2D cannot start (GDI
 *              present). Only damaged pixels are rasterized and uploaded.
 *
 * VEXEL_RENDER_BACKEND=software|vulkan|direct2d overrides AUTO.
 *
 * Coordinates are logical (DPI-independent) pixels; the canvas scales by
 * vx_surface_desc.dpi_scale. Damage rects are physical pixels.
 *
 * Every frame is clipped to its damage rect, so only invalidated pixels are
 * redrawn. Backends keep the previous frame's pixels outside the damage.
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

/* METAL is reserved (no macOS backend before v0.3): VX_ERROR_UNSUPPORTED. */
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

/* Maximum depth of the clip stack. */
#define VX_CANVAS_MAX_CLIP_DEPTH 64

VX_EXTERN_C_BEGIN

/* Optional start-up shortcut: begin creating the GPU device for `backend`
 * (enum vx_render_backend) on a background thread now, so it overlaps
 * creating the window, loading fonts and building the UI. The next
 * vx_canvas_create that uses that backend adopts it (waiting for it if it
 * is not done) instead of creating its own. Today only Direct2D (AUTO on
 * Windows) has anything to prepare; elsewhere this does nothing. Call it
 * first, before vx_window_create; calling it again does nothing. Honors
 * VEXEL_RENDER_BACKEND and VEXEL_WINDOW_BACKEND (headless: nothing to
 * do). VX_ERROR_INVALID_ARGUMENT for an unknown backend. */
VX_RENDER_API vx_result vx_render_prewarm(uint32_t backend);

VX_RENDER_API vx_result vx_canvas_create(const vx_canvas_desc *desc,
                                         vx_canvas **out_canvas);
VX_RENDER_API void vx_canvas_destroy(vx_canvas *canvas);

/* Recreate backing storage after a resize or DPI change. Contents are lost:
 * repaint the whole surface next. */
VX_RENDER_API vx_result vx_canvas_resize(vx_canvas *canvas,
                                         const vx_surface_desc *surface);

/* The backend actually in use (never AUTO). */
VX_RENDER_API uint32_t vx_canvas_backend(const vx_canvas *canvas);
/* Short description, e.g. "direct2d (hardware)", "vulkan (AMD Radeon ...)",
 * "software (blend2d, x11)". Static or canvas-owned storage. */
VX_RENDER_API const char *vx_canvas_backend_description(const vx_canvas *canvas);
/* True when presented pixels are composited with what is behind the window
 * using their alpha (VX_SURFACE_FLAG_TRANSPARENT honored). False means alpha
 * is ignored on screen: draw an opaque background. */
VX_RENDER_API bool vx_canvas_supports_transparency(const vx_canvas *canvas);

/* Release memory the renderer keeps only to make the next frames faster:
 * cached shadow masks, GPU driver staging memory and Direct2D caches. The
 * window keeps showing its last frame, and later frames recreate what they
 * need. Call it when the loop goes idle, e.g. one second after the last
 * painted frame, so memory after maximizing, resizing or animating drops
 * back to the idle budget. Not allowed between begin_frame and end_frame.
 *
 * Direct2D (Windows) also releases the GPU device here when the window is
 * minimized, not the foreground window, or has not drawn for
 * VEXEL_GPU_IDLE_RELEASE_SECONDS (default 10, "off" disables): a GPU driver
 * can hold 20+ MB for as long as a device exists. The window keeps its last
 * frame; the next frame draws on the CPU at once while the GPU comes back
 * on a background thread. So also call this ~10 s after the last frame and
 * when the window is minimized or loses focus. The backend description
 * reports the measured times. */
VX_RENDER_API vx_result vx_canvas_trim(vx_canvas *canvas);

/*
 * Begin a frame. Drawing is clipped to `damage` (physical pixels; NULL means
 * the whole surface). Must be paired with vx_canvas_end_frame().
 */
VX_RENDER_API vx_result vx_canvas_begin_frame(vx_canvas *canvas,
                                              const vx_irect *damage);

/* Runs registered render passes (see vx_register_render_pass), presents.
 * Pops any clips left on the stack. */
VX_RENDER_API vx_result vx_canvas_end_frame(vx_canvas *canvas);

/* Replace every pixel inside the current clip with `color` (no blending). */
VX_RENDER_API vx_result vx_canvas_clear(vx_canvas *canvas, vx_color color);
VX_RENDER_API vx_result vx_canvas_fill_rect(vx_canvas *canvas,
                                            const vx_rect *rect,
                                            vx_color color);
/* Anti-aliased rounded rectangle. Each radius is clamped to half the
 * shorter side. */
VX_RENDER_API vx_result vx_canvas_fill_rounded_rect(
    vx_canvas *canvas, const vx_rect *rect, const vx_corner_radii *radii,
    vx_color color);
/* Fill `rect` with a linear gradient from `start` to `end` (logical
 * coordinates, pad extend). 2..64 stops, offsets ascending in 0..1. */
VX_RENDER_API vx_result vx_canvas_fill_linear_gradient(
    vx_canvas *canvas, const vx_rect *rect, vx_point start, vx_point end,
    const vx_gradient_stop *stops, size_t stop_count);
/* Gaussian drop shadow of a rectangle. blur_radius follows the CSS
 * convention (standard deviation = blur_radius / 2). */
VX_RENDER_API vx_result vx_canvas_draw_shadow(vx_canvas *canvas,
                                              const vx_rect *rect,
                                              float blur_radius,
                                              vx_point offset, vx_color color);
/* Drop shadow of a rounded rectangle. */
VX_RENDER_API vx_result vx_canvas_draw_rounded_shadow(
    vx_canvas *canvas, const vx_rect *rect, const vx_corner_radii *radii,
    float blur_radius, vx_point offset, vx_color color);

/* Clip stack, logical pixels. Each push intersects with the current clip
 * (which starts as the frame's damage rect). Clips snap to whole physical
 * pixels. */
VX_RENDER_API vx_result vx_canvas_push_clip(vx_canvas *canvas,
                                            const vx_rect *rect);
VX_RENDER_API vx_result vx_canvas_pop_clip(vx_canvas *canvas);
VX_RENDER_API uint32_t vx_canvas_clip_depth(const vx_canvas *canvas);

/*
 * Draw blocks of `image` (glyph atlas pages, masks, bitmaps) at whole
 * physical pixels, clipped to the current clip:
 *   VX_PIXEL_A8         color times coverage (text, masks)
 *   VX_PIXEL_LCD_RGBA   per-channel coverage (subpixel text); drawn as
 *                       grayscale where the target is translucent
 *   VX_PIXEL_RGBA8_PREMUL  the image itself times color.a (emoji)
 * GPU renderers keep a texture per image id and upload only what changed
 * (see vx_image_view). vx_canvas_trim() drops those textures.
 */
VX_RENDER_API vx_result vx_canvas_draw_image_quads(vx_canvas *canvas,
                                                   const vx_image_view *image,
                                                   const vx_image_quad *quads,
                                                   size_t count, vx_color color);

/*
 * Read back the CPU framebuffer (software backend only): tightly packed
 * straight-alpha RGBA8, row stride = width * 4. Pointer valid until the next
 * frame, resize or destroy.
 */
VX_RENDER_API vx_result vx_canvas_read_pixels(const vx_canvas *canvas,
                                              const uint8_t **out_rgba,
                                              int32_t *out_width,
                                              int32_t *out_height);

VX_EXTERN_C_END

#endif /* VEXEL_RENDER_H */
