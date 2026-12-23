/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The MiyovUI Authors
 *
 * miyov/layout.h -- Layer 1 standalone layout solver (miyov-layout).
 *
 * A tree of nodes laid out with CSS Flexbox and CSS Grid rules, in logical
 * pixels. Zero dependencies on windows, widgets, text or rendering: leaf
 * nodes with intrinsic content (text, images) report their size through a
 * measure callback.
 *
 * Supported:
 *   Flexbox  direction (row/column, reversed), wrap / wrap-reverse,
 *            grow / shrink / basis with min/max clamping and the automatic
 *            minimum size, justify-content, align-items / align-self,
 *            align-content, row and column gaps, auto margins.
 *   Grid     explicit tracks (points, percent, fr, auto, min-content,
 *            max-content, minmax), implicit tracks, line-based placement
 *            with spans and negative lines, row or column auto-placement,
 *            intrinsic track sizing, justify/align items and self,
 *            justify/align content.
 *   Both     padding, border, margin, width / height / min / max in points
 *            or percent, aspect ratio, absolute positioning with insets,
 *            display none.
 *
 * Results are cached per node: changing a style, the measure callback or
 * the children marks the node and its ancestors dirty, and the next
 * mv_layout_compute() only re-solves what changed (or what a changed
 * constraint reaches). Not thread-safe: use a tree from one thread at a time.
 */
#ifndef MIYOV_LAYOUT_H
#define MIYOV_LAYOUT_H

#include "miyov/base.h"

#if defined(MV_STATIC)
#  define MV_LAYOUT_API
#elif defined(MV_BUILDING_LAYOUT)
#  define MV_LAYOUT_API MV_DLL_EXPORT
#else
#  define MV_LAYOUT_API MV_DLL_IMPORT
#endif

typedef struct mv_layout_node mv_layout_node;

/* A dimension value: auto, points, or percent of the containing block. */
enum mv_dimension_unit {
    MV_UNIT_AUTO = 0,
    MV_UNIT_POINTS = 1,
    MV_UNIT_PERCENT = 2 /* value 50 = 50% */
};

typedef struct mv_dimension {
    float value;
    uint32_t unit; /* enum mv_dimension_unit */
} mv_dimension;

enum mv_layout_display {
    MV_DISPLAY_FLEX = 0,
    MV_DISPLAY_GRID = 1,
    MV_DISPLAY_NONE = 2
};

enum mv_flex_direction {
    MV_FLEX_ROW = 0,
    MV_FLEX_COLUMN = 1,
    MV_FLEX_ROW_REVERSE = 2,
    MV_FLEX_COLUMN_REVERSE = 3
};

enum mv_flex_wrap {
    MV_FLEX_NOWRAP = 0,
    MV_FLEX_WRAP = 1,
    MV_FLEX_WRAP_REVERSE = 2
};

/* Used by justify-content, align-items, align-self, align-content,
 * justify-items and justify-self. The SPACE_* values apply to
 * justify-content and align-content only. AUTO means the default: for
 * align-self and justify-self "the container's align-items /
 * justify-items", for the others "normal" (stretch, or start for
 * justify-content). */
enum mv_align {
    MV_ALIGN_AUTO = 0,
    MV_ALIGN_START = 1,
    MV_ALIGN_CENTER = 2,
    MV_ALIGN_END = 3,
    MV_ALIGN_STRETCH = 4,
    MV_ALIGN_SPACE_BETWEEN = 5,
    MV_ALIGN_SPACE_AROUND = 6,
    MV_ALIGN_SPACE_EVENLY = 7
};

enum mv_position_type {
    MV_POSITION_RELATIVE = 0, /* in flow */
    MV_POSITION_ABSOLUTE = 1  /* out of flow, placed by insets in the padding box */
};

enum mv_grid_auto_flow {
    MV_GRID_FLOW_ROW = 0,
    MV_GRID_FLOW_COLUMN = 1
};

/* Bit flags for mv_layout_style.margin_auto: that margin is "auto". */
enum mv_margin_auto_flags {
    MV_MARGIN_AUTO_LEFT = 1U << 0,
    MV_MARGIN_AUTO_TOP = 1U << 1,
    MV_MARGIN_AUTO_RIGHT = 1U << 2,
    MV_MARGIN_AUTO_BOTTOM = 1U << 3
};

typedef struct mv_edges {
    float left;
    float top;
    float right;
    float bottom;
} mv_edges;

/* Grid track sizing function: minmax(min, max). A fixed track uses the
 * same value for both; "1fr" is {AUTO, FR 1}, as in CSS. */
enum mv_track_unit {
    MV_TRACK_AUTO = 0,
    MV_TRACK_POINTS = 1,
    MV_TRACK_PERCENT = 2,
    MV_TRACK_FR = 3, /* max only; as min it behaves like AUTO */
    MV_TRACK_MIN_CONTENT = 4,
    MV_TRACK_MAX_CONTENT = 5
};

typedef struct mv_track_size {
    float value;
    uint32_t unit; /* enum mv_track_unit */
} mv_track_size;

typedef struct mv_grid_track {
    mv_track_size min;
    mv_track_size max;
} mv_grid_track;

enum mv_grid_axis {
    MV_GRID_COLUMNS = 0,
    MV_GRID_ROWS = 1
};

typedef struct mv_layout_style {
    uint32_t struct_size;     /* sizeof(mv_layout_style) */
    uint32_t display;         /* enum mv_layout_display */
    uint32_t position;        /* enum mv_position_type */
    uint32_t direction;       /* enum mv_flex_direction */
    uint32_t wrap;            /* enum mv_flex_wrap */
    uint32_t justify_content; /* enum mv_align */
    uint32_t align_items;     /* enum mv_align */
    uint32_t align_self;      /* enum mv_align */
    uint32_t align_content;   /* enum mv_align */
    uint32_t justify_items;   /* enum mv_align (grid) */
    uint32_t justify_self;    /* enum mv_align (grid items) */
    mv_dimension width;
    mv_dimension height;
    mv_dimension min_width;
    mv_dimension min_height;
    mv_dimension max_width;
    mv_dimension max_height;
    float aspect_ratio;       /* width / height; 0 = none */
    float flex_grow;
    float flex_shrink;
    mv_dimension flex_basis;  /* AUTO = use width/height, else content */
    float row_gap;
    float column_gap;
    mv_edges padding;
    mv_edges border;          /* layout only: same effect as padding */
    mv_edges margin;
    uint32_t margin_auto;     /* enum mv_margin_auto_flags */
    /* Absolute positioning: offsets from the containing block's padding
     * box edges (AUTO = unset). */
    mv_dimension inset_left;
    mv_dimension inset_top;
    mv_dimension inset_right;
    mv_dimension inset_bottom;
    /* Grid item placement: 1-based line numbers, negative counts from the
     * end of the explicit grid, 0 = auto. Span >= 1 (0 means 1). */
    int32_t grid_column_start;
    uint32_t grid_column_span;
    int32_t grid_row_start;
    uint32_t grid_row_span;
    uint32_t grid_auto_flow;  /* enum mv_grid_auto_flow */
    mv_grid_track grid_auto_columns; /* size of implicit columns */
    mv_grid_track grid_auto_rows;    /* size of implicit rows */
} mv_layout_style;

/*
 * Measure callback for leaf nodes with intrinsic size (e.g. text). Returns
 * the content size (without padding and border) that fits `available`.
 * A component is INFINITY for "unconstrained" (max-content) and 0 for
 * "as small as possible" (min-content: wrap at every opportunity).
 */
typedef mv_size (*mv_measure_fn)(mv_layout_node *node, mv_size available,
                                 void *userdata);

MV_EXTERN_C_BEGIN

/* Fills `out_style` with the CSS initial values: display flex, row,
 * nowrap, auto sizes, grow 0, shrink 1, basis auto, every alignment AUTO
 * (CSS "normal"), spans 1, auto implicit grid tracks. Sizes are border-box
 * sizes (they include padding and border), as in Yoga. `struct_size` is
 * sizeof(mv_layout_style): it says how much of `out_style` may be written. */
MV_LAYOUT_API mv_result mv_layout_style_init(mv_layout_style *out_style, uint32_t struct_size);

MV_LAYOUT_API mv_result mv_layout_node_create(mv_layout_node **out_node);
/* Destroys `node` and all of its descendants. Detaches it from its parent. */
MV_LAYOUT_API void mv_layout_node_destroy(mv_layout_node *node);

MV_LAYOUT_API mv_result mv_layout_node_set_style(mv_layout_node *node,
                                                 const mv_layout_style *style);
MV_LAYOUT_API mv_result mv_layout_node_get_style(const mv_layout_node *node,
                                                 mv_layout_style *out_style);
MV_LAYOUT_API mv_result mv_layout_node_set_measure(mv_layout_node *node,
                                                   mv_measure_fn measure,
                                                   void *userdata);
MV_LAYOUT_API void *mv_layout_node_get_measure_userdata(const mv_layout_node *node);

/* Grid template for `axis` (enum mv_grid_axis). Copied; `count` may be 0.
 * At most 1024 tracks per axis. */
MV_LAYOUT_API mv_result mv_layout_node_set_grid_template(mv_layout_node *node,
                                                         uint32_t axis,
                                                         const mv_grid_track *tracks,
                                                         size_t count);

/* Takes ownership of `child`; it must not already have a parent. */
MV_LAYOUT_API mv_result mv_layout_node_append_child(mv_layout_node *parent,
                                                    mv_layout_node *child);
/* Takes ownership of `child` and inserts it before position `index`
 * (index == child count appends). */
MV_LAYOUT_API mv_result mv_layout_node_insert_child(mv_layout_node *parent,
                                                    mv_layout_node *child,
                                                    size_t index);
/* Releases ownership of `child` back to the caller. */
MV_LAYOUT_API mv_result mv_layout_node_remove_child(mv_layout_node *parent,
                                                    mv_layout_node *child);
MV_LAYOUT_API size_t mv_layout_node_child_count(const mv_layout_node *node);
MV_LAYOUT_API mv_layout_node *mv_layout_node_child_at(
    const mv_layout_node *node, size_t index);
MV_LAYOUT_API mv_layout_node *mv_layout_node_parent(const mv_layout_node *node);

/* Mark `node` (and its ancestors) as needing layout, e.g. when the content
 * its measure callback reports has changed. */
MV_LAYOUT_API void mv_layout_node_mark_dirty(mv_layout_node *node);
MV_LAYOUT_API bool mv_layout_node_is_dirty(const mv_layout_node *node);

/* Solve the subtree rooted at `root` within `available` logical pixels
 * (INFINITY = unconstrained in that axis). The root's own width/height
 * style applies; an auto root size fills `available` when finite and
 * otherwise shrinks to its content. `root` must have no parent
 * (MV_ERROR_INVALID_ARGUMENT otherwise). */
MV_LAYOUT_API mv_result mv_layout_compute(mv_layout_node *root,
                                          mv_size available);

/* Final border box relative to the parent's border box (the root's is
 * relative to the available area). */
MV_LAYOUT_API mv_result mv_layout_node_get_frame(const mv_layout_node *node,
                                                 mv_rect *out_frame);

/* Number of measure callbacks and node solves during the last
 * mv_layout_compute() call on this root, for cache diagnostics. */
MV_LAYOUT_API mv_result mv_layout_get_last_stats(const mv_layout_node *root,
                                                 uint32_t *out_measure_calls,
                                                 uint32_t *out_node_solves);

MV_EXTERN_C_END

#endif /* MIYOV_LAYOUT_H */
