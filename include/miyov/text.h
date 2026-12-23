/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The MiyovUI Authors
 *
 * miyov/text.h -- Layer 1 text shaping, fonts and glyph atlas (miyov-text).
 *
 * Fonts are rasterized with FreeType into a glyph atlas owned by the text
 * context; paragraphs are split by the Unicode bidi algorithm (SheenBidi),
 * itemized by script and font, shaped with HarfBuzz and wrapped at Unicode
 * line break opportunities (libunibreak). Every offset in this API is a
 * UTF-8 byte offset into the layout's text, and every geometry value is in
 * logical pixels unless stated.
 *
 * Nothing here needs a window or a renderer: miyov-text links only
 * miyov-base. mv_text_layout_draw() hands glyph quads and atlas pages
 * (mv_image_view, base.h) to a callback, which typically passes them to
 * mv_canvas_draw_image_quads() (render.h).
 *
 * Threading: a text context and everything created from it must be used
 * from one thread at a time.
 *
 * IME composition arrives as window events (MV_EVENT_IME_COMPOSITION and
 * MV_EVENT_TEXT_INPUT, window.h). An editor inserts the preedit text into
 * the string it lays out and underlines it with
 * mv_text_layout_selection_rects(); see examples/library_mode/text_editor.
 */
#ifndef MIYOV_TEXT_H
#define MIYOV_TEXT_H

#include "miyov/base.h"

#if defined(MV_STATIC)
#  define MV_TEXT_API
#elif defined(MV_BUILDING_TEXT)
#  define MV_TEXT_API MV_DLL_EXPORT
#else
#  define MV_TEXT_API MV_DLL_IMPORT
#endif

typedef struct mv_text_context mv_text_context; /* Font registry, faces, atlas. */
typedef struct mv_font mv_font;                 /* Fallback chain at one size. */
typedef struct mv_text_layout mv_text_layout;   /* Shaped, wrapped text. */

enum mv_font_weight {
    MV_FONT_WEIGHT_THIN = 100,
    MV_FONT_WEIGHT_LIGHT = 300,
    MV_FONT_WEIGHT_REGULAR = 400,
    MV_FONT_WEIGHT_MEDIUM = 500,
    MV_FONT_WEIGHT_SEMIBOLD = 600,
    MV_FONT_WEIGHT_BOLD = 700,
    MV_FONT_WEIGHT_BLACK = 900
};

enum mv_text_direction {
    MV_TEXT_DIRECTION_AUTO = 0, /* From the first strong character (UAX #9 P2). */
    MV_TEXT_DIRECTION_LTR = 1,
    MV_TEXT_DIRECTION_RTL = 2
};

enum mv_text_antialias {
    MV_TEXT_AA_GRAYSCALE = 0, /* MV_PIXEL_A8 atlas pages */
    MV_TEXT_AA_SUBPIXEL = 1,  /* MV_PIXEL_LCD_RGBA pages (horizontal RGB stripes) */
    MV_TEXT_AA_NONE = 2       /* MV_PIXEL_A8, coverage 0 or 255 */
};

enum mv_text_align {
    MV_TEXT_ALIGN_START = 0, /* left in LTR paragraphs, right in RTL ones */
    MV_TEXT_ALIGN_CENTER = 1,
    MV_TEXT_ALIGN_END = 2,
    MV_TEXT_ALIGN_LEFT = 3,
    MV_TEXT_ALIGN_RIGHT = 4
};

typedef struct mv_font_desc {
    uint32_t struct_size; /* sizeof(mv_font_desc) */
    /* UTF-8 fallback chain, e.g. "Inter, Noto Sans Arabic, sans-serif".
     * Each name is a registered family (mv_font_register_*) or a system
     * family; "sans-serif", "serif" and "monospace" are generic families.
     * Characters no listed family covers fall back to a system font chosen
     * per character (fontconfig on Linux, DirectWrite on Windows). NULL or
     * "" means "sans-serif". */
    const char *family;
    float size;           /* em size in logical pixels, > 0 */
    uint32_t weight;      /* enum mv_font_weight; 0 means regular */
    bool italic;
} mv_font_desc;

typedef struct mv_font_metrics {
    float ascent;      /* above the baseline, positive */
    float descent;     /* below the baseline, positive */
    float line_gap;
    float line_height; /* ascent + descent + line_gap */
} mv_font_metrics;

typedef struct mv_text_metrics {
    float width;      /* widest line, trailing spaces excluded */
    float height;     /* all lines */
    float ascent;     /* first line */
    float descent;    /* last line */
    float line_gap;
    uint32_t line_count;
} mv_text_metrics;

typedef struct mv_text_layout_desc {
    uint32_t struct_size; /* sizeof(mv_text_layout_desc) */
    const char *utf8;     /* copied; invalid sequences show as U+FFFD */
    size_t utf8_length;   /* bytes, not counting any terminator */
    mv_font *font;        /* must outlive the layout */
    float max_width;      /* <= 0 disables wrapping; "\n" always breaks */
    uint32_t direction;   /* enum mv_text_direction (base direction) */
    uint32_t align;       /* enum mv_text_align */
    float line_spacing;   /* line height multiplier; 0 means 1.0 */
} mv_text_layout_desc;

typedef struct mv_text_line {
    size_t byte_start;  /* first byte of the line */
    size_t byte_end;    /* one past the last byte, before any "\n" */
    float x;            /* left edge of the line's ink box (after alignment) */
    float y;            /* top of the line box */
    float width;        /* trailing spaces excluded */
    float height;
    float baseline;     /* y of the baseline, from the top of the layout */
    uint32_t direction; /* resolved paragraph direction: LTR or RTL */
} mv_text_line;

enum mv_caret_motion {
    MV_CARET_PREV_CHAR = 0,   /* previous grapheme cluster (logical) */
    MV_CARET_NEXT_CHAR = 1,   /* next grapheme cluster (logical) */
    MV_CARET_PREV_WORD = 2,   /* start of the previous word (UAX #29) */
    MV_CARET_NEXT_WORD = 3,   /* end of the next word */
    MV_CARET_LINE_START = 4,  /* start of the visual line */
    MV_CARET_LINE_END = 5,    /* end of the visual line */
    MV_CARET_LINE_UP = 6,     /* same x on the previous line */
    MV_CARET_LINE_DOWN = 7,   /* same x on the next line */
    MV_CARET_VISUAL_LEFT = 8, /* one grapheme to the left on screen (bidi aware) */
    MV_CARET_VISUAL_RIGHT = 9 /* one grapheme to the right on screen */
};

/*
 * Receives glyphs to draw: `count` quads (physical pixels, relative to the
 * surface) that all sample `atlas`. The view and quads are valid only during
 * the call. Typically forwards to mv_canvas_draw_image_quads().
 */
typedef void (*mv_glyph_batch_fn)(const mv_image_view *atlas, const mv_image_quad *quads,
                                  size_t count, void *userdata);

/* Counters for memory checks and diagnostics. */
typedef struct mv_text_stats {
    uint32_t struct_size;    /* sizeof(mv_text_stats) */
    uint32_t face_count;     /* font files open */
    uint32_t atlas_pages;
    uint32_t glyphs_cached;
    size_t atlas_bytes;      /* pixel memory of every atlas page */
    uint64_t glyphs_rasterized; /* since the context was created */
} mv_text_stats;

MV_EXTERN_C_BEGIN

/* Context ---------------------------------------------------------------- */

MV_TEXT_API mv_result mv_text_context_create(mv_text_context **out_context);
/* Destroy fonts and layouts created from the context first. */
MV_TEXT_API void mv_text_context_destroy(mv_text_context *context);

/* Rasterization mode for glyphs drawn from now on (cached glyphs of the old
 * mode are dropped). */
MV_TEXT_API mv_result mv_text_context_set_antialias(mv_text_context *context,
                                           uint32_t mode);

/* Drop the glyph atlas and cached system font lookups. Fonts and layouts
 * stay valid; glyphs are rasterized again when next drawn. Call when the
 * app goes idle to return to the idle memory budget. */
MV_TEXT_API mv_result mv_text_context_trim(mv_text_context *context);

MV_TEXT_API mv_result mv_text_context_get_stats(const mv_text_context *context,
                                               mv_text_stats *out_stats);

/* Fonts ------------------------------------------------------------------ */

/* Register a font under `family`. The data is copied. One face per family
 * (bold and italic are synthesized when a family has no such face). */
MV_TEXT_API mv_result mv_font_register_memory(mv_text_context *context,
                                             const char *family,
                                             const void *data, size_t size);
/* Register a font file (TrueType, OpenType, TTC: face 0). The file is read
 * when the family is first used. */
MV_TEXT_API mv_result mv_font_register_file(mv_text_context *context,
                                           const char *family,
                                           const char *path_utf8);

/* Resolve the family chain. MV_ERROR_NOT_FOUND when no family in the chain
 * and no system default font could be loaded. */
MV_TEXT_API mv_result mv_font_create(mv_text_context *context,
                                    const mv_font_desc *desc,
                                    mv_font **out_font);
MV_TEXT_API void mv_font_destroy(mv_font *font);

/* Metrics of the first font in the chain. */
MV_TEXT_API mv_result mv_font_get_metrics(const mv_font *font,
                                         mv_font_metrics *out_metrics);

/* Copies the UTF-8 family name of the n-th face the font uses (0 = primary;
 * system fallback faces are appended as they are needed). Returns the full
 * length, snprintf style; 0 when `index` is out of range. */
MV_TEXT_API size_t mv_font_get_face_family(const mv_font *font, size_t index,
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
MV_TEXT_API mv_result mv_font_prefetch(mv_font *font);

/* Layout ----------------------------------------------------------------- */

MV_TEXT_API mv_result mv_text_layout_create(mv_text_context *context,
                                           const mv_text_layout_desc *desc,
                                           mv_text_layout **out_layout);
MV_TEXT_API void mv_text_layout_destroy(mv_text_layout *layout);

MV_TEXT_API mv_result mv_text_layout_get_metrics(const mv_text_layout *layout,
                                                mv_text_metrics *out_metrics);

MV_TEXT_API mv_result mv_text_layout_get_line(const mv_text_layout *layout,
                                             uint32_t index,
                                             mv_text_line *out_line);

/* Caret hit testing: logical point (relative to the layout's top-left) ->
 * the nearest caret position, a UTF-8 byte offset on a grapheme boundary.
 * Points above, below or beside the text clamp to the nearest line. */
MV_TEXT_API mv_result mv_text_layout_hit_test(const mv_text_layout *layout,
                                             mv_point point,
                                             size_t *out_byte_offset);

/* UTF-8 byte offset -> caret rectangle (zero width, line height). An
 * offset where a line wraps belongs to the start of the next line. Offsets
 * inside a grapheme snap back to its start. */
MV_TEXT_API mv_result mv_text_layout_caret_rect(const mv_text_layout *layout,
                                               size_t byte_offset,
                                               mv_rect *out_rect);

/* Rectangles covering the bytes [start, end) (either order): one or more
 * per line, several where bidi runs split a selection visually. Writes up
 * to `capacity` rects and stores the total needed in *out_count; returns
 * MV_ERROR_LIMIT_REACHED when `capacity` was too small. `rects` may be
 * NULL when `capacity` is 0 (to query the count). */
MV_TEXT_API mv_result mv_text_layout_selection_rects(const mv_text_layout *layout,
                                                    size_t start, size_t end,
                                                    mv_rect *rects, size_t capacity,
                                                    size_t *out_count);

/* The grapheme clusters of one line (the steps a caret makes), in logical
 * order, with their horizontal extent relative to the layout: one pass
 * over the line, for building accessibility text runs or per-character
 * hit boxes without a selection query per character. Writes up to
 * `capacity` clusters and stores the total in *out_count; returns
 * MV_ERROR_LIMIT_REACHED when `capacity` was too small, MV_ERROR_NOT_FOUND
 * for a line index past the last line. `clusters` may be NULL when
 * `capacity` is 0 (to query the count). The "\n" that ends a line is not a
 * cluster. */
typedef struct mv_text_cluster {
    size_t byte_start;
    size_t byte_end;
    float x;            /* left edge, relative to the layout */
    float width;        /* >= 0 */
    uint32_t direction; /* LTR or RTL: the run the cluster belongs to */
} mv_text_cluster;

MV_TEXT_API mv_result mv_text_layout_get_line_clusters(const mv_text_layout *layout,
                                                      uint32_t line_index,
                                                      mv_text_cluster *clusters,
                                                      size_t capacity, size_t *out_count);

/* Move a caret (enum mv_caret_motion). Returns the new offset in
 * *out_byte_offset; at the ends of the text it stays where it is. */
MV_TEXT_API mv_result mv_text_layout_move_caret(const mv_text_layout *layout,
                                               size_t byte_offset, uint32_t motion,
                                               size_t *out_byte_offset);

/*
 * Emit the glyphs of every line that intersects `clip` (logical, relative to
 * the surface; NULL = all lines), with the layout's top-left at `origin`
 * (logical) and rasterized for `scale` (physical / logical, the canvas DPI
 * scale). Glyphs are rasterized into the atlas on first use. `callback` is
 * called once per atlas page batch.
 */
MV_TEXT_API mv_result mv_text_layout_draw(const mv_text_layout *layout, mv_point origin,
                                         float scale, const mv_rect *clip,
                                         mv_glyph_batch_fn callback, void *userdata);

/* UTF-8 helpers (grapheme clusters, UAX #29) -------------------------------- */

/* Offset of the next / previous grapheme cluster boundary. Returns
 * `length` / 0 at the ends. */
MV_TEXT_API size_t mv_utf8_next_grapheme(const char *utf8, size_t length,
                                        size_t byte_offset);
MV_TEXT_API size_t mv_utf8_prev_grapheme(const char *utf8, size_t length,
                                        size_t byte_offset);

MV_EXTERN_C_END

#endif /* MIYOV_TEXT_H */
