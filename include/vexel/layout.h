/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The VexelUI Authors
 *
 * vexel/layout.h -- Layer 1 standalone layout solver (vexel-layout).
 *
 * Zero dependencies on windows, widgets or rendering. PHASE 0 PLACEHOLDER:
 * Phase 0 provides the
 * node tree (ownership, styles, dirty tracking). The Flexbox/Grid solver
 * arrives in Phase 2; until then vx_layout_compute() returns
 * VX_ERROR_NOT_IMPLEMENTED.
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

/* A dimension value: VX_LAYOUT_AUTO, points, or percent of parent. */
enum vx_dimension_unit {
    VX_UNIT_AUTO = 0,
    VX_UNIT_POINTS = 1,
    VX_UNIT_PERCENT = 2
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

typedef struct vx_edges {
    float left;
    float top;
    float right;
    float bottom;
} vx_edges;

typedef struct vx_layout_style {
    uint32_t struct_size;     /* sizeof(vx_layout_style) */
    uint32_t display;         /* enum vx_layout_display */
    uint32_t direction;       /* enum vx_flex_direction */
    uint32_t justify_content; /* enum vx_align */
    uint32_t align_items;     /* enum vx_align */
    vx_dimension width;
    vx_dimension height;
    vx_dimension min_width;
    vx_dimension min_height;
    vx_dimension max_width;
    vx_dimension max_height;
    float flex_grow;
    float flex_shrink;
    vx_dimension flex_basis;
    float gap;
    vx_edges padding;
    vx_edges margin;
} vx_layout_style;

/* Measure callback for leaf nodes with intrinsic size (e.g. text). */
typedef vx_size (*vx_measure_fn)(vx_layout_node *node, vx_size available,
                                 void *userdata);

VX_EXTERN_C_BEGIN

/* Fills `out_style` with defaults (auto sizes, row, shrink 1). */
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

/* Takes ownership of `child`; it must not already have a parent. */
VX_LAYOUT_API vx_result vx_layout_node_append_child(vx_layout_node *parent,
                                                    vx_layout_node *child);
/* Releases ownership of `child` back to the caller. */
VX_LAYOUT_API vx_result vx_layout_node_remove_child(vx_layout_node *parent,
                                                    vx_layout_node *child);
VX_LAYOUT_API size_t vx_layout_node_child_count(const vx_layout_node *node);
VX_LAYOUT_API vx_layout_node *vx_layout_node_child_at(
    const vx_layout_node *node, size_t index);

VX_LAYOUT_API void vx_layout_node_mark_dirty(vx_layout_node *node);
VX_LAYOUT_API bool vx_layout_node_is_dirty(const vx_layout_node *node);

/* Solve the subtree rooted at `root` within `available` logical pixels.
 * PHASE 0 PLACEHOLDER: returns VX_ERROR_NOT_IMPLEMENTED until Phase 2. */
VX_LAYOUT_API vx_result vx_layout_compute(vx_layout_node *root,
                                          vx_size available);

/* Final frame relative to the parent's content box origin.
 * PHASE 0 PLACEHOLDER: stays zero until the Phase 2 solver runs. */
VX_LAYOUT_API vx_result vx_layout_node_get_frame(const vx_layout_node *node,
                                                 vx_rect *out_frame);

VX_EXTERN_C_END

#endif /* VEXEL_LAYOUT_H */
