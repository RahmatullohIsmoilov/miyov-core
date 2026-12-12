/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The VexelUI Authors
 *
 * vexel/text.h -- Layer 1 text shaping, fonts and IME (vexel-text).
 *
 * PHASE 0 PLACEHOLDER: Phase 0 defines the ABI and a working text context. Font loading, HarfBuzz
 * shaping and FreeType atlases land in Phase 2 and currently return
 * VX_ERROR_NOT_IMPLEMENTED.
 */
#ifndef VEXEL_TEXT_H
#define VEXEL_TEXT_H

#include "vexel/base.h"

#if defined(VX_STATIC)
#  define VX_TEXT_API
#elif defined(VX_BUILDING_TEXT)
#  define VX_TEXT_API VX_DLL_EXPORT
#else
#  define VX_TEXT_API VX_DLL_IMPORT
#endif

typedef struct vx_text_context vx_text_context; /* Font registry + caches. */
typedef struct vx_font vx_font;                 /* Face at a given size. */
typedef struct vx_text_layout vx_text_layout;   /* Shaped paragraph. */

enum vx_font_weight {
    VX_FONT_WEIGHT_THIN = 100,
    VX_FONT_WEIGHT_LIGHT = 300,
    VX_FONT_WEIGHT_REGULAR = 400,
    VX_FONT_WEIGHT_MEDIUM = 500,
    VX_FONT_WEIGHT_SEMIBOLD = 600,
    VX_FONT_WEIGHT_BOLD = 700,
    VX_FONT_WEIGHT_BLACK = 900
};

enum vx_text_direction {
    VX_TEXT_DIRECTION_AUTO = 0,
    VX_TEXT_DIRECTION_LTR = 1,
    VX_TEXT_DIRECTION_RTL = 2
};

enum vx_text_antialias {
    VX_TEXT_AA_GRAYSCALE = 0,
    VX_TEXT_AA_SUBPIXEL = 1,
    VX_TEXT_AA_NONE = 2
};

typedef struct vx_font_desc {
    uint32_t struct_size; /* sizeof(vx_font_desc) */
    const char *family;   /* UTF-8 family name or fallback chain "A,B,C" */
    float size;           /* logical pixels */
    uint32_t weight;      /* enum vx_font_weight */
    bool italic;
} vx_font_desc;

typedef struct vx_text_metrics {
    float width;
    float height;
    float ascent;
    float descent;
    float line_gap;
    uint32_t line_count;
} vx_text_metrics;

typedef struct vx_text_layout_desc {
    uint32_t struct_size; /* sizeof(vx_text_layout_desc) */
    const char *utf8;
    size_t utf8_length;   /* bytes, not counting any terminator */
    vx_font *font;
    float max_width;      /* <= 0 disables wrapping */
    uint32_t direction;   /* enum vx_text_direction */
} vx_text_layout_desc;

/* IME composition state forwarded from the platform (IMM32, IBus, Fcitx). */
typedef struct vx_ime_composition {
    const char *preedit_utf8;
    int32_t cursor_byte_offset;
    int32_t selection_start;
    int32_t selection_end;
} vx_ime_composition;

VX_EXTERN_C_BEGIN

VX_TEXT_API vx_result vx_text_context_create(vx_text_context **out_context);
VX_TEXT_API void vx_text_context_destroy(vx_text_context *context);

VX_TEXT_API vx_result vx_text_set_antialias(vx_text_context *context,
                                           uint32_t mode);

VX_TEXT_API vx_result vx_font_register_memory(vx_text_context *context,
                                             const char *family,
                                             const void *data, size_t size);
VX_TEXT_API vx_result vx_font_register_file(vx_text_context *context,
                                           const char *family,
                                           const char *path_utf8);

/* PHASE 0 PLACEHOLDER: returns VX_ERROR_NOT_IMPLEMENTED until Phase 2. */
VX_TEXT_API vx_result vx_font_create(vx_text_context *context,
                                    const vx_font_desc *desc,
                                    vx_font **out_font);
VX_TEXT_API void vx_font_destroy(vx_font *font);

/* PHASE 0 PLACEHOLDER: returns VX_ERROR_NOT_IMPLEMENTED until Phase 2. */
VX_TEXT_API vx_result vx_text_layout_create(vx_text_context *context,
                                           const vx_text_layout_desc *desc,
                                           vx_text_layout **out_layout);
VX_TEXT_API void vx_text_layout_destroy(vx_text_layout *layout);
/* PHASE 0 PLACEHOLDER: returns VX_ERROR_NOT_IMPLEMENTED until Phase 2. */
VX_TEXT_API vx_result vx_text_layout_get_metrics(const vx_text_layout *layout,
                                                vx_text_metrics *out_metrics);

/* Caret hit testing: logical point -> UTF-8 byte offset.
 * PHASE 0 PLACEHOLDER: returns VX_ERROR_NOT_IMPLEMENTED until Phase 2. */
VX_TEXT_API vx_result vx_text_layout_hit_test(const vx_text_layout *layout,
                                             vx_point point,
                                             size_t *out_byte_offset);
/* UTF-8 byte offset -> caret rectangle.
 * PHASE 0 PLACEHOLDER: returns VX_ERROR_NOT_IMPLEMENTED until Phase 2. */
VX_TEXT_API vx_result vx_text_layout_caret_rect(const vx_text_layout *layout,
                                               size_t byte_offset,
                                               vx_rect *out_rect);

VX_EXTERN_C_END

#endif /* VEXEL_TEXT_H */
