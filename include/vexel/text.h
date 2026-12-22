/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The VexelUI Authors
 *
 * vexel/text.h -- Layer 1 text shaping, fonts and glyph atlas (vexel-text).
 *
 * Fonts are rasterized with FreeType into a glyph atlas owned by the text
 * context; paragraphs are split by the Unicode bidi algorithm (SheenBidi),
 * itemized by script and font, shaped with HarfBuzz and wrapped at Unicode
 * line break opportunities (libunibreak). Every offset in this API is a
 * UTF-8 byte offset into the layout's text, and every geometry value is in
 * logical pixels unless stated.
 *
 * Nothing here needs a window or a renderer: vexel-text links only
 * vexel-base. vx_text_layout_draw() hands glyph quads and atlas pages
 * (vx_image_view, base.h) to a callback, which typically passes them to
 * vx_canvas_draw_image_quads() (render.h).
 *
 * Threading: a text context and everything created from it must be used
 * from one thread at a time.
 *
 * IME composition arrives as window events (VX_EVENT_IME_COMPOSITION and
 * VX_EVENT_TEXT_INPUT, window.h). An editor inserts the preedit text into
 * the string it lays out and underlines it with
 * vx_text_layout_selection_rects(); see examples/library_mode/text_editor.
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

typedef struct vx_text_context vx_text_context; /* Font registry, faces, atlas. */
typedef struct vx_font vx_font;                 /* Fallback chain at one size. */
typedef struct vx_text_layout vx_text_layout;   /* Shaped, wrapped text. */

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
    VX_TEXT_DIRECTION_AUTO = 0, /* From the first strong character (UAX #9 P2). */
    VX_TEXT_DIRECTION_LTR = 1,
    VX_TEXT_DIRECTION_RTL = 2
};

enum vx_text_antialias {
    VX_TEXT_AA_GRAYSCALE = 0, /* VX_PIXEL_A8 atlas pages */
    VX_TEXT_AA_SUBPIXEL = 1,  /* VX_PIXEL_LCD_RGBA pages (horizontal RGB stripes) */
    VX_TEXT_AA_NONE = 2       /* VX_PIXEL_A8, coverage 0 or 255 */
};

enum vx_text_align {
    VX_TEXT_ALIGN_START = 0, /* left in LTR paragraphs, right in RTL ones */
    VX_TEXT_ALIGN_CENTER = 1,
    VX_TEXT_ALIGN_END = 2,
    VX_TEXT_ALIGN_LEFT = 3,
    VX_TEXT_ALIGN_RIGHT = 4
};

typedef struct vx_font_desc {
    uint32_t struct_size; /* sizeof(vx_font_desc) */
    /* UTF-8 fallback chain, e.g. "Inter, Noto Sans Arabic, sans-serif".
     * Each name is a registered family (vx_font_register_*) or a system
     * family; "sans-serif", "serif" and "monospace" are generic families.
     * Characters no listed family covers fall back to a system font chosen
     * per character (fontconfig on Linux, DirectWrite on Windows). NULL or
     * "" means "sans-serif". */
    const char *family;
    float size;           /* em size in logical pixels, > 0 */
    uint32_t weight;      /* enum vx_font_weight; 0 means regular */
    bool italic;
} vx_font_desc;

typedef struct vx_font_metrics {
    float ascent;      /* above the baseline, positive */
    float descent;     /* below the baseline, positive */
    float line_gap;
    float line_height; /* ascent + descent + line_gap */
} vx_font_metrics;

typedef struct vx_text_metrics {
    float width;      /* widest line, trailing spaces excluded */
    float height;     /* all lines */
    float ascent;     /* first line */
    float descent;    /* last line */
    float line_gap;
    uint32_t line_count;
} vx_text_metrics;

typedef struct vx_text_layout_desc {
    uint32_t struct_size; /* sizeof(vx_text_layout_desc) */
    const char *utf8;     /* copied; invalid sequences show as U+FFFD */
    size_t utf8_length;   /* bytes, not counting any terminator */
    vx_font *font;        /* must outlive the layout */
    float max_width;      /* <= 0 disables wrapping; "\n" always breaks */
    uint32_t direction;   /* enum vx_text_direction (base direction) */
    uint32_t align;       /* enum vx_text_align */
    float line_spacing;   /* line height multiplier; 0 means 1.0 */
} vx_text_layout_desc;

typedef struct vx_text_line {
    size_t byte_start;  /* first byte of the line */
    size_t byte_end;    /* one past the last byte, before any "\n" */
    float x;            /* left edge of the line's ink box (after alignment) */
    float y;            /* top of the line box */
    float width;        /* trailing spaces excluded */
    float height;
    float baseline;     /* y of the baseline, from the top of the layout */
    uint32_t direction; /* resolved paragraph direction: LTR or RTL */
} vx_text_line;

enum vx_caret_motion {
    VX_CARET_PREV_CHAR = 0,   /* previous grapheme cluster (logical) */
    VX_CARET_NEXT_CHAR = 1,   /* next grapheme cluster (logical) */
    VX_CARET_PREV_WORD = 2,   /* start of the previous word (UAX #29) */
    VX_CARET_NEXT_WORD = 3,   /* end of the next word */
    VX_CARET_LINE_START = 4,  /* start of the visual line */
    VX_CARET_LINE_END = 5,    /* end of the visual line */
    VX_CARET_LINE_UP = 6,     /* same x on the previous line */
    VX_CARET_LINE_DOWN = 7,   /* same x on the next line */
    VX_CARET_VISUAL_LEFT = 8, /* one grapheme to the left on screen (bidi aware) */
    VX_CARET_VISUAL_RIGHT = 9 /* one grapheme to the right on screen */
};

/*
 * Receives glyphs to draw: `count` quads (physical pixels, relative to the
 * surface) that all sample `atlas`. The view and quads are valid only during
 * the call. Typically forwards to vx_canvas_draw_image_quads().
 */
typedef void (*vx_glyph_batch_fn)(const vx_image_view *atlas, const vx_image_quad *quads,
                                  size_t count, void *userdata);

/* Counters for memory checks and diagnostics. */
typedef struct vx_text_stats {
    uint32_t struct_size;    /* sizeof(vx_text_stats) */
    uint32_t face_count;     /* font files open */
    uint32_t atlas_pages;
    uint32_t glyphs_cached;
    size_t atlas_bytes;      /* pixel memory of every atlas page */
    uint64_t glyphs_rasterized; /* since the context was created */
} vx_text_stats;

VX_EXTERN_C_BEGIN

/* Context ---------------------------------------------------------------- */

VX_TEXT_API vx_result vx_text_context_create(vx_text_context **out_context);
/* Destroy fonts and layouts created from the context first. */
VX_TEXT_API void vx_text_context_destroy(vx_text_context *context);

/* Rasterization mode for glyphs drawn from now on (cached glyphs of the old
 * mode are dropped). */
VX_TEXT_API vx_result vx_text_set_antialias(vx_text_context *context,
                                           uint32_t mode);

/* Drop the glyph atlas and cached system font lookups. Fonts and layouts
 * stay valid; glyphs are rasterized again when next drawn. Call when the
 * app goes idle to return to the idle memory budget. */
VX_TEXT_API vx_result vx_text_context_trim(vx_text_context *context);

VX_TEXT_API vx_result vx_text_context_get_stats(const vx_text_context *context,
                                               vx_text_stats *out_stats);

/* Fonts ------------------------------------------------------------------ */

/* Register a font under `family`. The data is copied. One face per family
 * (bold and italic are synthesized when a family has no such face). */
VX_TEXT_API vx_result vx_font_register_memory(vx_text_context *context,
                                             const char *family,
                                             const void *data, size_t size);
/* Register a font file (TrueType, OpenType, TTC: face 0). The file is read
 * when the family is first used. */
VX_TEXT_API vx_result vx_font_register_file(vx_text_context *context,
                                           const char *family,
                                           const char *path_utf8);

/* Resolve the family chain. VX_ERROR_NOT_FOUND when no family in the chain
 * and no system default font could be loaded. */
VX_TEXT_API vx_result vx_font_create(vx_text_context *context,
                                    const vx_font_desc *desc,
                                    vx_font **out_font);
VX_TEXT_API void vx_font_destroy(vx_font *font);

/* Metrics of the first font in the chain. */
VX_TEXT_API vx_result vx_font_get_metrics(const vx_font *font,
                                         vx_font_metrics *out_metrics);

/* Copies the UTF-8 family name of the n-th face the font uses (0 = primary;
 * system fallback faces are appended as they are needed). Returns the full
 * length, snprintf style; 0 when `index` is out of range. */
VX_TEXT_API size_t vx_font_get_face_family(const vx_font *font, size_t index,
                                          char *buffer, size_t buffer_size);

/* Reads ahead the font files of the font's family chain (not system fallbacks
 * appended later) into memory. Font files are mapped and read lazily:
 * the first frame that draws a glyph from a file not read yet waits on the
 * disk for its outline and tables (tens of milliseconds when the file is
 * cold, e.g. on a freshly booted machine). Call it outside any frame, e.g.
 * right after a frame was presented, for fonts a later frame will need.
 * It starts the reads and returns without waiting for them (an OS
 * read-ahead into the file cache); no-op for fonts registered from memory.
 * The pages are file-backed and shared, and stay out of the working set
 * until a frame reads them. */
VX_TEXT_API vx_result vx_font_prefetch(vx_font *font);

/* Layout ----------------------------------------------------------------- */

VX_TEXT_API vx_result vx_text_layout_create(vx_text_context *context,
                                           const vx_text_layout_desc *desc,
                                           vx_text_layout **out_layout);
VX_TEXT_API void vx_text_layout_destroy(vx_text_layout *layout);

VX_TEXT_API vx_result vx_text_layout_get_metrics(const vx_text_layout *layout,
                                                vx_text_metrics *out_metrics);

VX_TEXT_API vx_result vx_text_layout_get_line(const vx_text_layout *layout,
                                             uint32_t index,
                                             vx_text_line *out_line);

/* Caret hit testing: logical point (relative to the layout's top-left) ->
 * the nearest caret position, a UTF-8 byte offset on a grapheme boundary.
 * Points above, below or beside the text clamp to the nearest line. */
VX_TEXT_API vx_result vx_text_layout_hit_test(const vx_text_layout *layout,
                                             vx_point point,
                                             size_t *out_byte_offset);

/* UTF-8 byte offset -> caret rectangle (zero width, line height). An
 * offset where a line wraps belongs to the start of the next line. Offsets
 * inside a grapheme snap back to its start. */
VX_TEXT_API vx_result vx_text_layout_caret_rect(const vx_text_layout *layout,
                                               size_t byte_offset,
                                               vx_rect *out_rect);

/* Rectangles covering the bytes [start, end) (either order): one or more
 * per line, several where bidi runs split a selection visually. Writes up
 * to `capacity` rects and stores the total needed in *out_count; returns
 * VX_ERROR_LIMIT_REACHED when `capacity` was too small. `rects` may be
 * NULL when `capacity` is 0 (to query the count). */
VX_TEXT_API vx_result vx_text_layout_selection_rects(const vx_text_layout *layout,
                                                    size_t start, size_t end,
                                                    vx_rect *rects, size_t capacity,
                                                    size_t *out_count);

/* The grapheme clusters of one line (the steps a caret makes), in logical
 * order, with their horizontal extent relative to the layout: one pass
 * over the line, for building accessibility text runs or per-character
 * hit boxes without a selection query per character. Writes up to
 * `capacity` clusters and stores the total in *out_count; returns
 * VX_ERROR_LIMIT_REACHED when `capacity` was too small, VX_ERROR_NOT_FOUND
 * for a line index past the last line. `clusters` may be NULL when
 * `capacity` is 0 (to query the count). The "\n" that ends a line is not a
 * cluster. */
typedef struct vx_text_cluster {
    size_t byte_start;
    size_t byte_end;
    float x;            /* left edge, relative to the layout */
    float width;        /* >= 0 */
    uint32_t direction; /* LTR or RTL: the run the cluster belongs to */
} vx_text_cluster;

VX_TEXT_API vx_result vx_text_layout_get_line_clusters(const vx_text_layout *layout,
                                                      uint32_t line_index,
                                                      vx_text_cluster *clusters,
                                                      size_t capacity, size_t *out_count);

/* Move a caret (enum vx_caret_motion). Returns the new offset in
 * *out_byte_offset; at the ends of the text it stays where it is. */
VX_TEXT_API vx_result vx_text_layout_move_caret(const vx_text_layout *layout,
                                               size_t byte_offset, uint32_t motion,
                                               size_t *out_byte_offset);

/*
 * Emit the glyphs of every line that intersects `clip` (logical, relative to
 * the surface; NULL = all lines), with the layout's top-left at `origin`
 * (logical) and rasterized for `scale` (physical / logical, the canvas DPI
 * scale). Glyphs are rasterized into the atlas on first use. `callback` is
 * called once per atlas page batch.
 */
VX_TEXT_API vx_result vx_text_layout_draw(const vx_text_layout *layout, vx_point origin,
                                         float scale, const vx_rect *clip,
                                         vx_glyph_batch_fn callback, void *userdata);

/* UTF-8 helpers (grapheme clusters, UAX #29) -------------------------------- */

/* Offset of the next / previous grapheme cluster boundary. Returns
 * `length` / 0 at the ends. */
VX_TEXT_API size_t vx_utf8_next_grapheme(const char *utf8, size_t length,
                                        size_t byte_offset);
VX_TEXT_API size_t vx_utf8_prev_grapheme(const char *utf8, size_t length,
                                        size_t byte_offset);

VX_EXTERN_C_END

#endif /* VEXEL_TEXT_H */
