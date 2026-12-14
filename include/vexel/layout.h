/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The VexelUI Authors
 *
 * vexel/layout.h -- Layer 1 standalone layout solver (vexel-layout).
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
 * vx_layout_compute() only re-solves what changed (or what a changed
 * constraint reaches). Not thread-safe: use a tree from one thread at a time.
 */
#ifndef VEXEL_LAYOUT_H
#define VEXEL_LAYOUT_H

#include "vexel/base.h"

#if defined(VX_STATIC)
#  define VX_LAYOUT_API
#elif defined(VX_BUILDING_LAYOUT)
#  define VX_LAYOUT_API VX_DLL_EXPORT
#else
#  define VX_LAYOUT_API VX_DLL_IMPORT
#endif

typedef struct vx_layout_node vx_layout_node;

/* A dimension value: auto, points, or percent of the containing block. */
enum vx_dimension_unit {
    VX_UNIT_AUTO = 0,
    VX_UNIT_POINTS = 1,
    VX_UNIT_PERCENT = 2 /* value 50 = 50% */
};

typedef struct vx_dimension {
    float value;
    uint32_t unit; /* enum vx_dimension_unit */
} vx_dimension;

enum vx_layout_display {
    VX_DISPLAY_FLEX = 0,
    VX_DISPLAY_GRID = 1,
    VX_DISPLAY_NONE = 2
};

enum vx_flex_direction {
    VX_FLEX_ROW = 0,
    VX_FLEX_COLUMN = 1,
    VX_FLEX_ROW_REVERSE = 2,
    VX_FLEX_COLUMN_REVERSE = 3
};

enum vx_flex_wrap {
    VX_FLEX_NOWRAP = 0,
    VX_FLEX_WRAP = 1,
    VX_FLEX_WRAP_REVERSE = 2
};

/* Used by justify-content, align-items, align-self, align-content,
 * justify-items and justify-self. The SPACE_* values apply to
 * justify-content and align-content only. AUTO means the default: for
 * align-self and justify-self "the container's align-items /
 * justify-items", for the others "normal" (stretch, or start for
 * justify-content). */
enum vx_align {
    VX_ALIGN_AUTO = 0,
    VX_ALIGN_START = 1,
    VX_ALIGN_CENTER = 2,
    VX_ALIGN_END = 3,
    VX_ALIGN_STRETCH = 4,
    VX_ALIGN_SPACE_BETWEEN = 5,
    VX_ALIGN_SPACE_AROUND = 6,
    VX_ALIGN_SPACE_EVENLY = 7
};

enum vx_position_type {
    VX_POSITION_RELATIVE = 0, /* in flow */
    VX_POSITION_ABSOLUTE = 1  /* out of flow, placed by insets in the padding box */
};

enum vx_grid_auto_flow {
    VX_GRID_FLOW_ROW = 0,
    VX_GRID_FLOW_COLUMN = 1
};

/* Bit flags for vx_layout_style.margin_auto: that margin is "auto". */
enum vx_margin_auto_flags {
    VX_MARGIN_AUTO_LEFT = 1U << 0,
    VX_MARGIN_AUTO_TOP = 1U << 1,
    VX_MARGIN_AUTO_RIGHT = 1U << 2,
    VX_MARGIN_AUTO_BOTTOM = 1U << 3
};

typedef struct vx_edges {
    float left;
    float top;
    float right;
    float bottom;
} vx_edges;

/* Grid track sizing function: minmax(min, max). A fixed track uses the
 * same value for both; "1fr" is {AUTO, FR 1}, as in CSS. */
enum vx_track_unit {
    VX_TRACK_AUTO = 0,
    VX_TRACK_POINTS = 1,
    VX_TRACK_PERCENT = 2,
    VX_TRACK_FR = 3, /* max only; as min it behaves like AUTO */
    VX_TRACK_MIN_CONTENT = 4,
    VX_TRACK_MAX_CONTENT = 5
};

typedef struct vx_track_size {
    float value;
    uint32_t unit; /* enum vx_track_unit */
} vx_track_size;

typedef struct vx_grid_track {
    vx_track_size min;
    vx_track_size max;
} vx_grid_track;

enum vx_grid_axis {
    VX_GRID_COLUMNS = 0,
    VX_GRID_ROWS = 1
};

typedef struct vx_layout_style {
    uint32_t struct_size;     /* sizeof(vx_layout_style) */
    uint32_t display;         /* enum vx_layout_display */
    uint32_t position;        /* enum vx_position_type */
    uint32_t direction;       /* enum vx_flex_direction */
    uint32_t wrap;            /* enum vx_flex_wrap */
    uint32_t justify_content; /* enum vx_align */
    uint32_t align_items;     /* enum vx_align */
    uint32_t align_self;      /* enum vx_align */
    uint32_t align_content;   /* enum vx_align */
    uint32_t justify_items;   /* enum vx_align (grid) */
    uint32_t justify_self;    /* enum vx_align (grid items) */
    vx_dimension width;
    vx_dimension height;
    vx_dimension min_width;
    vx_dimension min_height;
    vx_dimension max_width;
    vx_dimension max_height;
    float aspect_ratio;       /* width / height; 0 = none */
    float flex_grow;
    float flex_shrink;
    vx_dimension flex_basis;  /* AUTO = use width/height, else content */
    float row_gap;
    float column_gap;
    vx_edges padding;
    vx_edges border;          /* layout only: same effect as padding */
    vx_edges margin;
    uint32_t margin_auto;     /* enum vx_margin_auto_flags */
    /* Absolute positioning: offsets from the containing block's padding
     * box edges (AUTO = unset). */
    vx_dimension inset_left;
    vx_dimension inset_top;
    vx_dimension inset_right;
    vx_dimension inset_bottom;
    /* Grid item placement: 1-based line numbers, negative counts from the
     * end of the explicit grid, 0 = auto. Span >= 1 (0 means 1). */
    int32_t grid_column_start;
    uint32_t grid_column_span;
    int32_t grid_row_start;
    uint32_t grid_row_span;
    uint32_t grid_auto_flow;  /* enum vx_grid_auto_flow */
    vx_grid_track grid_auto_columns; /* size of implicit columns */
    vx_grid_track grid_auto_rows;    /* size of implicit rows */
} vx_layout_style;

/*
 * Measure callback for leaf nodes with intrinsic size (e.g. text). Returns
 * the content size (without padding and border) that fits `available`.
 * A component is INFINITY for "unconstrained" (max-content) and 0 for
 * "as small as possible" (min-content: wrap at every opportunity).
 */
typedef vx_size (*vx_measure_fn)(vx_layout_node *node, vx_size available,
                                 void *userdata);

VX_EXTERN_C_BEGIN

/* Fills `out_style` with the CSS initial values: display flex, row,
 * nowrap, auto sizes, grow 0, shrink 1, basis auto, every alignment AUTO
 * (CSS "normal"), spans 1, auto implicit grid tracks. Sizes are border-box
 * sizes (they include padding and border), as in Yoga. */
VX_LAYOUT_API void vx_layout_style_init(vx_layout_style *out_style);

VX_LAYOUT_API vx_result vx_layout_node_create(vx_layout_node **out_node);
/* Destroys `node` and all of its descendants. Detaches it from its parent. */
VX_LAYOUT_API void vx_layout_node_destroy(vx_layout_node *node);

VX_LAYOUT_API vx_result vx_layout_node_set_style(vx_layout_node *node,
                                                 const vx_layout_style *style);
VX_LAYOUT_API vx_result vx_layout_node_get_style(const vx_layout_node *node,
                                                 vx_layout_style *out_style);
VX_LAYOUT_API vx_result vx_layout_node_set_measure(vx_layout_node *node,
                                                   vx_measure_fn measure,
                                                   void *userdata);
VX_LAYOUT_API void *vx_layout_node_get_measure_userdata(const vx_layout_node *node);

/* Grid template for `axis` (enum vx_grid_axis). Copied; `count` may be 0.
 * At most 1024 tracks per axis. */
VX_LAYOUT_API vx_result vx_layout_node_set_grid_template(vx_layout_node *node,
                                                         uint32_t axis,
                                                         const vx_grid_track *tracks,
                                                         size_t count);

/* Takes ownership of `child`; it must not already have a parent. */
VX_LAYOUT_API vx_result vx_layout_node_append_child(vx_layout_node *parent,
                                                    vx_layout_node *child);
/* Takes ownership of `child` and inserts it before position `index`
 * (index == child count appends). */
VX_LAYOUT_API vx_result vx_layout_node_insert_child(vx_layout_node *parent,
                                                    vx_layout_node *child,
                                                    size_t index);
/* Releases ownership of `child` back to the caller. */
VX_LAYOUT_API vx_result vx_layout_node_remove_child(vx_layout_node *parent,
                                                    vx_layout_node *child);
VX_LAYOUT_API size_t vx_layout_node_child_count(const vx_layout_node *node);
VX_LAYOUT_API vx_layout_node *vx_layout_node_child_at(
    const vx_layout_node *node, size_t index);
VX_LAYOUT_API vx_layout_node *vx_layout_node_parent(const vx_layout_node *node);

/* Mark `node` (and its ancestors) as needing layout, e.g. when the content
 * its measure callback reports has changed. */
VX_LAYOUT_API void vx_layout_node_mark_dirty(vx_layout_node *node);
VX_LAYOUT_API bool vx_layout_node_is_dirty(const vx_layout_node *node);

/* Solve the subtree rooted at `root` within `available` logical pixels
 * (INFINITY = unconstrained in that axis). The root's own width/height
 * style applies; an auto root size fills `available` when finite and
 * otherwise shrinks to its content. `root` must have no parent
 * (VX_ERROR_INVALID_ARGUMENT otherwise). */
VX_LAYOUT_API vx_result vx_layout_compute(vx_layout_node *root,
                                          vx_size available);

/* Final border box relative to the parent's border box (the root's is
 * relative to the available area). */
VX_LAYOUT_API vx_result vx_layout_node_get_frame(const vx_layout_node *node,
                                                 vx_rect *out_frame);

/* Number of measure callbacks and node solves during the last
 * vx_layout_compute() call on this root, for cache diagnostics. */
VX_LAYOUT_API vx_result vx_layout_get_last_stats(const vx_layout_node *root,
                                                 uint32_t *out_measure_calls,
                                                 uint32_t *out_node_solves);

VX_EXTERN_C_END

#endif /* VEXEL_LAYOUT_H */
