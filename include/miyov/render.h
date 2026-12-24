/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The MiyovUI Authors
 *
 * miyov/render.h -- Layer 1 2D canvas (miyov-render).
 *
 * The canvas draws onto a mv_surface_desc, so miyov-render never links
 * miyov-window. Backends:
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
 * MIYOV_RENDER_BACKEND=software|vulkan|direct2d overrides AUTO.
 *
 * Coordinates are logical (DPI-independent) pixels; the canvas scales by
 * mv_surface_desc.dpi_scale. Damage rects are physical pixels.
 *
 * Every frame is clipped to its damage rect, so only invalidated pixels are
 * redrawn. Backends keep the previous frame's pixels outside the damage.
 */
#ifndef MIYOV_RENDER_H
#define MIYOV_RENDER_H

#include "miyov/base.h"

#if defined(MV_STATIC)
#  define MV_RENDER_API
#elif defined(MV_BUILDING_RENDER)
#  define MV_RENDER_API MV_DLL_EXPORT
#else
#  define MV_RENDER_API MV_DLL_IMPORT
#endif

/* Opaque canvas handle bound to one surface. */
typedef struct mv_canvas mv_canvas;

/* METAL is reserved for the macOS backend: MV_ERROR_UNSUPPORTED. */
enum mv_render_backend {
    MV_RENDER_BACKEND_AUTO = 0,
    MV_RENDER_BACKEND_SOFTWARE = 1,
    MV_RENDER_BACKEND_DIRECT2D = 2,
    MV_RENDER_BACKEND_VULKAN = 3,
    MV_RENDER_BACKEND_METAL = 4
};

typedef struct mv_canvas_desc {
    uint32_t struct_size; /* sizeof(mv_canvas_desc) */
    uint32_t backend;     /* enum mv_render_backend */
    const mv_surface_desc *surface; /* required; copied */
} mv_canvas_desc;

typedef struct mv_corner_radii {
    float top_left;
    float top_right;
    float bottom_right;
    float bottom_left;
} mv_corner_radii;

typedef struct mv_gradient_stop {
    float offset; /* 0..1 */
    mv_color color;
} mv_gradient_stop;

/* Maximum depth of the clip stack. */
#define MV_CANVAS_MAX_CLIP_DEPTH 64

MV_EXTERN_C_BEGIN

/* Optional start-up shortcut: begin creating the GPU device for `backend`
 * (enum mv_render_backend) on a background thread now, so it overlaps
 * creating the window, loading fonts and building the UI. The next
 * mv_canvas_create that uses that backend adopts it (waiting for it if it
 * is not done) instead of creating its own. Today only Direct2D (AUTO on
 * Windows) has anything to prepare; elsewhere this does nothing. Call it
 * first, before mv_window_create; calling it again does nothing. Honors
 * MIYOV_RENDER_BACKEND and MIYOV_WINDOW_BACKEND (headless: nothing to
 * do). MV_ERROR_INVALID_ARGUMENT for an unknown backend. */
MV_RENDER_API mv_result mv_render_prewarm(uint32_t backend);

MV_RENDER_API mv_result mv_canvas_create(const mv_canvas_desc *desc,
                                         mv_canvas **out_canvas);
MV_RENDER_API void mv_canvas_destroy(mv_canvas *canvas);

/* Recreate backing storage after a resize or DPI change. Contents are lost:
 * repaint the whole surface next. */
MV_RENDER_API mv_result mv_canvas_resize(mv_canvas *canvas,
                                         const mv_surface_desc *surface);

/* The backend actually in use (never AUTO). */
MV_RENDER_API uint32_t mv_canvas_backend(const mv_canvas *canvas);
/* Short description, e.g. "direct2d (hardware)", "vulkan (AMD Radeon ...)",
 * "software (blend2d, x11)". Static or canvas-owned storage. */
MV_RENDER_API const char *mv_canvas_backend_description(const mv_canvas *canvas);
/* True when presented pixels are composited with what is behind the window
 * using their alpha (MV_SURFACE_FLAG_TRANSPARENT honored). False means alpha
 * is ignored on screen: draw an opaque background. */
MV_RENDER_API bool mv_canvas_supports_transparency(const mv_canvas *canvas);

/* Release memory the renderer keeps only to make the next frames faster:
 * cached shadow masks, GPU driver staging memory and Direct2D caches. The
 * window keeps showing its last frame, and later frames recreate what they
 * need. Call it when the loop goes idle, e.g. one second after the last
 * painted frame, so memory after maximizing, resizing or animating drops
 * back to the idle budget. Not allowed between begin_frame and end_frame.
 *
 * Direct2D (Windows) also releases the GPU device here when the window is
 * minimized, not the foreground window, or has not drawn for
 * MIYOV_GPU_IDLE_RELEASE_SECONDS (default 10, "off" disables): a GPU driver
 * can hold 20+ MB for as long as a device exists. The window keeps its last
 * frame, and the next ones draw on the CPU at once. Windows also start that
 * way; the GPU comes in from a background thread for longer animations,
 * heavy frames and large windows (MIYOV_GPU_START=1 starts on it). So also call this ~10 s after the last frame and
 * when the window is minimized or loses focus. The backend description
 * reports the measured times. */
MV_RENDER_API mv_result mv_canvas_trim(mv_canvas *canvas);

/*
 * Begin a frame. Drawing is clipped to `damage` (physical pixels; NULL means
 * the whole surface). Must be paired with mv_canvas_end_frame().
 */
MV_RENDER_API mv_result mv_canvas_begin_frame(mv_canvas *canvas,
                                              const mv_irect *damage);

/* Runs registered render passes (see mv_register_render_pass), presents.
 * Pops any clips left on the stack. */
MV_RENDER_API mv_result mv_canvas_end_frame(mv_canvas *canvas);

/* Replace every pixel inside the current clip with `color` (no blending). */
MV_RENDER_API mv_result mv_canvas_clear(mv_canvas *canvas, mv_color color);
MV_RENDER_API mv_result mv_canvas_fill_rect(mv_canvas *canvas,
                                            const mv_rect *rect,
                                            mv_color color);
/* Anti-aliased rounded rectangle. Each radius is clamped to half the
 * shorter side. */
MV_RENDER_API mv_result mv_canvas_fill_rounded_rect(
    mv_canvas *canvas, const mv_rect *rect, const mv_corner_radii *radii,
    mv_color color);
/* Fill `rect` with a linear gradient from `start` to `end` (logical
 * coordinates, pad extend). 2..64 stops, offsets ascending in 0..1. */
MV_RENDER_API mv_result mv_canvas_fill_linear_gradient(
    mv_canvas *canvas, const mv_rect *rect, mv_point start, mv_point end,
    const mv_gradient_stop *stops, size_t stop_count);
/* Gaussian drop shadow of a rectangle. blur_radius follows the CSS
 * convention (standard deviation = blur_radius / 2). */
MV_RENDER_API mv_result mv_canvas_draw_shadow(mv_canvas *canvas,
                                              const mv_rect *rect,
                                              float blur_radius,
                                              mv_point offset, mv_color color);
/* Drop shadow of a rounded rectangle. */
MV_RENDER_API mv_result mv_canvas_draw_rounded_shadow(
    mv_canvas *canvas, const mv_rect *rect, const mv_corner_radii *radii,
    float blur_radius, mv_point offset, mv_color color);

/* Clip stack, logical pixels. Each push intersects with the current clip
 * (which starts as the frame's damage rect). Clips snap to whole physical
 * pixels. */
MV_RENDER_API mv_result mv_canvas_push_clip(mv_canvas *canvas,
                                            const mv_rect *rect);
MV_RENDER_API mv_result mv_canvas_pop_clip(mv_canvas *canvas);
MV_RENDER_API uint32_t mv_canvas_clip_depth(const mv_canvas *canvas);

/*
 * Draw blocks of `image` (glyph atlas pages, masks, bitmaps) at whole
 * physical pixels, clipped to the current clip:
 *   MV_PIXEL_A8         color times coverage (text, masks)
 *   MV_PIXEL_LCD_RGBA   per-channel coverage (subpixel text); drawn as
 *                       grayscale where the target is translucent
 *   MV_PIXEL_RGBA8_PREMUL  the image itself times color.a (emoji)
 * GPU renderers keep a texture per image id and upload only what changed
 * (see mv_image_view). mv_canvas_trim() drops those textures.
 */
MV_RENDER_API mv_result mv_canvas_draw_image_quads(mv_canvas *canvas,
                                                   const mv_image_view *image,
                                                   const mv_image_quad *quads,
                                                   size_t count, mv_color color);

/*
 * Read back the CPU framebuffer (software backend only): tightly packed
 * straight-alpha RGBA8, row stride = width * 4. Pointer valid until the next
 * frame, resize or destroy.
 */
MV_RENDER_API mv_result mv_canvas_read_pixels(const mv_canvas *canvas,
                                              const uint8_t **out_rgba,
                                              int32_t *out_width,
                                              int32_t *out_height);

MV_EXTERN_C_END

#endif /* MIYOV_RENDER_H */
