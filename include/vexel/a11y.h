/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The VexelUI Authors
 *
 * vexel/a11y.h -- Layer 1 accessibility tree (vexel-a11y).
 *
 * A platform-neutral node tree that Phase 2 bridges to Windows UI Automation
 * and Linux AT-SPI through AccessKit. Phase 0 keeps the tree in memory.
 */
#ifndef VEXEL_A11Y_H
#define VEXEL_A11Y_H

#include "vexel/base.h"

#if defined(VX_STATIC)
#  define VX_A11Y_API
#elif defined(VX_BUILDING_A11Y)
#  define VX_A11Y_API VX_DLL_EXPORT
#else
#  define VX_A11Y_API VX_DLL_IMPORT
#endif

typedef struct vx_a11y_tree vx_a11y_tree;
typedef struct vx_a11y_node vx_a11y_node;

/* Stable node identifier, unique within a tree. 0 is invalid. */
typedef uint64_t vx_a11y_node_id;

enum vx_a11y_role {
    VX_A11Y_ROLE_UNKNOWN = 0,
    VX_A11Y_ROLE_WINDOW = 1,
    VX_A11Y_ROLE_GROUP = 2,
    VX_A11Y_ROLE_BUTTON = 3,
    VX_A11Y_ROLE_LABEL = 4,
    VX_A11Y_ROLE_TEXT_INPUT = 5,
    VX_A11Y_ROLE_CHECKBOX = 6,
    VX_A11Y_ROLE_SWITCH = 7,
    VX_A11Y_ROLE_SLIDER = 8,
    VX_A11Y_ROLE_LIST = 9,
    VX_A11Y_ROLE_LIST_ITEM = 10,
    VX_A11Y_ROLE_MENU = 11,
    VX_A11Y_ROLE_MENU_ITEM = 12,
    VX_A11Y_ROLE_DIALOG = 13,
    VX_A11Y_ROLE_SCROLL_VIEW = 14,
    VX_A11Y_ROLE_COMBO_BOX = 15
};

enum vx_a11y_state_flags {
    VX_A11Y_STATE_FOCUSABLE = 1U << 0,
    VX_A11Y_STATE_FOCUSED = 1U << 1,
    VX_A11Y_STATE_DISABLED = 1U << 2,
    VX_A11Y_STATE_CHECKED = 1U << 3,
    VX_A11Y_STATE_EXPANDED = 1U << 4,
    VX_A11Y_STATE_HIDDEN = 1U << 5
};

VX_EXTERN_C_BEGIN

VX_A11Y_API vx_result vx_a11y_tree_create(vx_a11y_tree **out_tree);
VX_A11Y_API void vx_a11y_tree_destroy(vx_a11y_tree *tree);

/* Root node, owned by the tree. */
VX_A11Y_API vx_a11y_node *vx_a11y_tree_root(vx_a11y_tree *tree);

/* Creates a child owned by the tree. */
VX_A11Y_API vx_result vx_a11y_node_add_child(vx_a11y_node *parent,
                                             uint32_t role,
                                             vx_a11y_node **out_child);

VX_A11Y_API vx_a11y_node_id vx_a11y_node_get_id(const vx_a11y_node *node);
VX_A11Y_API uint32_t vx_a11y_node_get_role(const vx_a11y_node *node);
VX_A11Y_API vx_result vx_a11y_node_set_label(vx_a11y_node *node,
                                             const char *label_utf8);
/* Copies the label into `buffer` (NUL-terminated, truncated). */
VX_A11Y_API size_t vx_a11y_node_get_label(const vx_a11y_node *node,
                                          char *buffer, size_t buffer_size);
VX_A11Y_API vx_result vx_a11y_node_set_bounds(vx_a11y_node *node,
                                              const vx_rect *bounds);
VX_A11Y_API vx_result vx_a11y_node_set_state(vx_a11y_node *node,
                                             uint32_t state_flags);
VX_A11Y_API uint32_t vx_a11y_node_get_state(const vx_a11y_node *node);

VX_A11Y_API size_t vx_a11y_tree_node_count(const vx_a11y_tree *tree);

/* Push the tree to the OS accessibility API (Phase 2: AccessKit). */
VX_A11Y_API vx_result vx_a11y_tree_publish(vx_a11y_tree *tree);

VX_EXTERN_C_END

#endif /* VEXEL_A11Y_H */
