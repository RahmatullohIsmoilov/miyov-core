/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The MiyovUI Authors
 *
 * miyov/base.h -- Shared C11 ABI foundation for every MiyovUI module.
 *
 * Contents: export macros, API versioning, error codes, and the plain-old-data
 * geometry/color/surface types that cross module boundaries. This header is
 * strict ISO C11 and also valid C++ (C++20 and later). It must never include
 * C++ standard library headers or expose C++ types.
 */
#ifndef MIYOV_BASE_H
#define MIYOV_BASE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ------------------------------------------------------------------------- */
/* Linkage and symbol export                                                  */
/* ------------------------------------------------------------------------- */

#ifdef __cplusplus
#  define MV_EXTERN_C_BEGIN extern "C" {
#  define MV_EXTERN_C_END }
#else
#  define MV_EXTERN_C_BEGIN
#  define MV_EXTERN_C_END
#endif

#if defined(_WIN32) || defined(__CYGWIN__)
#  define MV_DLL_EXPORT __declspec(dllexport)
#  define MV_DLL_IMPORT __declspec(dllimport)
#elif defined(__GNUC__) || defined(__clang__)
#  define MV_DLL_EXPORT __attribute__((visibility("default")))
#  define MV_DLL_IMPORT __attribute__((visibility("default")))
#else
#  define MV_DLL_EXPORT
#  define MV_DLL_IMPORT
#endif

/*
 * Every module defines its own MV_<MODULE>_API macro using this pattern so
 * that one shared library can import symbols from another while exporting its
 * own. MV_STATIC is defined (by CMake, PUBLIC) for static builds.
 */
#if defined(MV_STATIC)
#  define MV_BASE_API
#elif defined(MV_BUILDING_BASE)
#  define MV_BASE_API MV_DLL_EXPORT
#else
#  define MV_BASE_API MV_DLL_IMPORT
#endif

/* ------------------------------------------------------------------------- */
/* API versioning                                                             */
/* ------------------------------------------------------------------------- */

/*
 * Packed as major(10 bits) | minor(10 bits) | patch(12 bits). The macros use
 * `0U +` instead of casts so they stay warning-free under C++
 * -Wold-style-cast as well as C11.
 */
#define MV_MAKE_VERSION(major, minor, patch)                                   \
    (((0U + (major)) << 22U) | ((0U + (minor)) << 12U) | (0U + (patch)))
#define MV_VERSION_MAJOR(v) (((0U + (v)) >> 22U) & 0x3FFU)
#define MV_VERSION_MINOR(v) (((0U + (v)) >> 12U) & 0x3FFU)
#define MV_VERSION_PATCH(v) ((0U + (v)) & 0xFFFU)

/*
 * ABI STABILITY: from the v0.1.0 release on, later versions with the same
 * major version keep every function, enum value and struct field of
 * miyov/miyov.h as it is. They only add: new functions, new enum values, and
 * new fields at the end of structs that start with `struct_size`. A program
 * built against an older header keeps working; a field it does not know
 * counts as 0. Pre-releases (0.1.0-alpha, -beta, -rc) may still change.
 * Structs without `struct_size` never grow. miyov/testing.h is not covered.
 */
#define MV_API_VERSION_MAJOR_VALUE 0
#define MV_API_VERSION_MINOR_VALUE 1
#define MV_API_VERSION_PATCH_VALUE 0

/* The ABI version these headers describe. Compare with mv_api_version(). */
#define MV_API_VERSION                                                         \
    MV_MAKE_VERSION(MV_API_VERSION_MAJOR_VALUE, MV_API_VERSION_MINOR_VALUE,    \
                    MV_API_VERSION_PATCH_VALUE)

/* ------------------------------------------------------------------------- */
/* Error codes                                                                */
/* ------------------------------------------------------------------------- */

/* Fixed-width result type: enum sizes are not part of a stable C ABI. */
typedef int32_t mv_result;

enum mv_result_code {
    MV_OK = 0,
    MV_ERROR_UNKNOWN = -1,
    MV_ERROR_INVALID_ARGUMENT = -2,
    MV_ERROR_OUT_OF_MEMORY = -3,
    /* Reserved: no function returns it today. */
    MV_ERROR_NOT_IMPLEMENTED = -4,
    MV_ERROR_UNSUPPORTED = -5,
    MV_ERROR_PLATFORM = -6,
    MV_ERROR_ABI_MISMATCH = -7,
    MV_ERROR_ALREADY_EXISTS = -8,
    MV_ERROR_NOT_FOUND = -9,
    MV_ERROR_INVALID_STATE = -10,
    MV_ERROR_LIMIT_REACHED = -11,
    /* The user dismissed a dialog, or an operation was cancelled. */
    MV_ERROR_CANCELLED = -12
};

#define MV_SUCCEEDED(r) ((r) >= 0)
#define MV_FAILED(r) ((r) < 0)

/* ------------------------------------------------------------------------- */
/* Plain data types shared across modules                                     */
/* ------------------------------------------------------------------------- */

typedef struct mv_point {
    float x;
    float y;
} mv_point;

typedef struct mv_size {
    float width;
    float height;
} mv_size;

/* Rectangles are in logical (DPI-independent) pixels unless stated. */
typedef struct mv_rect {
    float x;
    float y;
    float width;
    float height;
} mv_rect;

/* Integer rectangle in physical pixels, used for damage regions. */
typedef struct mv_irect {
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
} mv_irect;

/* Straight (non-premultiplied) RGBA, each channel 0..1. */
typedef struct mv_color {
    float r;
    float g;
    float b;
    float a;
} mv_color;

/* Native platform handle kinds carried by mv_surface_desc. miyov-window
 * produces HEADLESS, WIN32, X11 and WAYLAND; COCOA is reserved for
 * the macOS backend. */
enum mv_surface_kind {
    MV_SURFACE_HEADLESS = 0, /* CPU framebuffer, no OS window. */
    MV_SURFACE_WIN32 = 1,    /* native_window = HWND */
    MV_SURFACE_X11 = 2,      /* native_display = Display*, native_window = Window */
    MV_SURFACE_WAYLAND = 3,  /* native_display = wl_display*, native_window = wl_surface* */
    MV_SURFACE_COCOA = 4     /* native_window = NSView* */
};

enum mv_surface_flags {
    /* The window composites per-pixel alpha: render with premultiplied
     * alpha instead of an opaque swap chain. */
    MV_SURFACE_FLAG_TRANSPARENT = 1U << 0
};

/*
 * Describes a drawable target. Produced by miyov-window and consumed by
 * miyov-render, which keeps those two modules link-independent.
 */
typedef struct mv_surface_desc {
    uint32_t struct_size; /* sizeof(mv_surface_desc) */
    uint32_t kind;        /* enum mv_surface_kind */
    void *native_display;
    void *native_window;
    int32_t pixel_width;  /* physical pixels */
    int32_t pixel_height; /* physical pixels */
    float dpi_scale;      /* physical / logical */
    uint32_t flags;       /* enum mv_surface_flags */
} mv_surface_desc;

/* Pixel formats of mv_image_view. */
enum mv_pixel_format {
    /* 1 byte per pixel: coverage. Drawn as the quad color times coverage
     * (grayscale glyphs, masks). */
    MV_PIXEL_A8 = 0,
    /* 4 bytes per pixel: R, G, B coverage for the matching subpixel stripe,
     * then the maximum of the three (subpixel glyphs). */
    MV_PIXEL_LCD_RGBA = 1,
    /* 4 bytes per pixel: premultiplied R, G, B, A (color glyphs, emoji).
     * Drawn as is, times the quad color's alpha. */
    MV_PIXEL_RGBA8_PREMUL = 2
};

/*
 * A CPU image shared between modules without copying, e.g. a glyph atlas
 * page produced by miyov-text and drawn by miyov-render. `id` names the
 * image for as long as it exists (GPU renderers cache a texture per id);
 * `version` changes whenever pixels change. `dirty` is the area changed
 * since version `dirty_base_version`: a renderer whose copy is at that
 * version may update only `dirty`, any other copy is replaced whole.
 */
typedef struct mv_image_view {
    uint32_t struct_size; /* sizeof(mv_image_view) */
    uint32_t format;      /* enum mv_pixel_format */
    int32_t width;
    int32_t height;
    int32_t stride;       /* bytes per row */
    const uint8_t *pixels;
    uint64_t id;          /* unique per image, never 0 */
    uint64_t version;
    uint64_t dirty_base_version;
    mv_irect dirty;       /* physical pixels of the image */
} mv_image_view;

/* Copy a width x height block from (src_x, src_y) in an image to
 * (dst_x, dst_y) on a surface. Physical pixels. */
typedef struct mv_image_quad {
    int32_t dst_x;
    int32_t dst_y;
    int32_t src_x;
    int32_t src_y;
    int32_t width;
    int32_t height;
} mv_image_quad;

MV_EXTERN_C_BEGIN

/* Runtime ABI version of the loaded library (compare with MV_API_VERSION). */
MV_BASE_API uint32_t mv_api_version(void);

/* Human-readable "major.minor.patch" string, static storage. */
MV_BASE_API const char *mv_api_version_string(void);

/*
 * True when code compiled against `header_version` can use this runtime:
 * same major version and runtime minor >= header minor. Headers older than
 * 0.1 (before the ABI was stable) never match.
 */
MV_BASE_API bool mv_api_version_compatible(uint32_t header_version);

/* Static English description of a mv_result value. Never returns NULL. */
MV_BASE_API const char *mv_result_string(mv_result result);

MV_EXTERN_C_END

#endif /* MIYOV_BASE_H */
