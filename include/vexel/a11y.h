/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The VexelUI Authors
 *
 * vexel/a11y.h -- Layer 1 accessibility tree (vexel-a11y).
 *
 * The shape of this API follows the AccessKit C bridge that Phase 2
 * integrates (accesskit-c), so the Phase 2 implementation is a direct
 * translation:
 *
 *   vx_a11y_node_id            -> accesskit_node_id (uint64_t)
 *   enum vx_a11y_role          -> accesskit_role
 *   enum vx_a11y_action        -> accesskit_action
 *   vx_a11y_action_request     -> accesskit_action_request
 *   vx_a11y_action_fn          -> the adapter's action handler callback
 *   vx_a11y_tree_set_focus     -> accesskit_tree_update focus
 *   vx_a11y_tree_publish       -> build an accesskit_tree_update and push it
 *                                 to the platform adapter
 *   vx_a11y_tree_attach        -> Windows subclassing adapter (HWND) or the
 *                                 Unix AT-SPI adapter
 *
 * PHASE 0 PLACEHOLDER: Phase 0 keeps the tree in memory only; attach/publish return
 * VX_ERROR_NOT_IMPLEMENTED until Phase 2.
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

/* Stable node identifier, unique within a tree. 0 is invalid.
 * Same width and meaning as accesskit_node_id. */
typedef uint64_t vx_a11y_node_id;

/* Subset of accesskit_role used by the core widgets. */
enum vx_a11y_role {
    VX_A11Y_ROLE_UNKNOWN = 0,      /* accesskit: Unknown */
    VX_A11Y_ROLE_WINDOW = 1,       /* accesskit: Window */
    VX_A11Y_ROLE_GROUP = 2,        /* accesskit: Group */
    VX_A11Y_ROLE_BUTTON = 3,       /* accesskit: Button */
    VX_A11Y_ROLE_LABEL = 4,        /* accesskit: Label */
    VX_A11Y_ROLE_TEXT_INPUT = 5,   /* accesskit: TextInput */
    VX_A11Y_ROLE_CHECKBOX = 6,     /* accesskit: CheckBox */
    VX_A11Y_ROLE_SWITCH = 7,       /* accesskit: Switch */
    VX_A11Y_ROLE_SLIDER = 8,       /* accesskit: Slider */
    VX_A11Y_ROLE_LIST = 9,         /* accesskit: List */
    VX_A11Y_ROLE_LIST_ITEM = 10,   /* accesskit: ListItem */
    VX_A11Y_ROLE_MENU = 11,        /* accesskit: Menu */
    VX_A11Y_ROLE_MENU_ITEM = 12,   /* accesskit: MenuItem */
    VX_A11Y_ROLE_DIALOG = 13,      /* accesskit: Dialog */
    VX_A11Y_ROLE_SCROLL_VIEW = 14, /* accesskit: ScrollView */
    VX_A11Y_ROLE_COMBO_BOX = 15    /* accesskit: ComboBox */
};

/* Actions assistive technology can request (subset of accesskit_action). */
enum vx_a11y_action {
    VX_A11Y_ACTION_CLICK = 0,
    VX_A11Y_ACTION_FOCUS = 1,
    VX_A11Y_ACTION_BLUR = 2,
    VX_A11Y_ACTION_INCREMENT = 3,
    VX_A11Y_ACTION_DECREMENT = 4,
    VX_A11Y_ACTION_SCROLL_INTO_VIEW = 5,
    VX_A11Y_ACTION_SET_VALUE = 6,
    VX_A11Y_ACTION_SHOW_CONTEXT_MENU = 7
};

/* Node state. Keyboard focus is tree-level (vx_a11y_tree_set_focus), as in
 * AccessKit, so it is not a node flag. */
enum vx_a11y_state_flags {
    VX_A11Y_STATE_FOCUSABLE = 1U << 0,
    VX_A11Y_STATE_DISABLED = 1U << 1,
    VX_A11Y_STATE_CHECKED = 1U << 2,
    VX_A11Y_STATE_EXPANDED = 1U << 3,
    VX_A11Y_STATE_HIDDEN = 1U << 4
};

typedef struct vx_a11y_action_request {
    uint32_t struct_size;   /* sizeof(vx_a11y_action_request) */
    uint32_t action;        /* enum vx_a11y_action */
    vx_a11y_node_id target;
    const char *value_utf8; /* VX_A11Y_ACTION_SET_VALUE only, else NULL */
} vx_a11y_action_request;

/* PHASE 0 PLACEHOLDER: stored but never called until Phase 2.
 * Called (Phase 2: by the platform adapter) when assistive technology
 * requests an action. May be called from a non-UI thread. */
typedef void (*vx_a11y_action_fn)(const vx_a11y_action_request *request,
                                  void *userdata);

VX_EXTERN_C_BEGIN

VX_A11Y_API vx_result vx_a11y_tree_create(vx_a11y_tree **out_tree);
VX_A11Y_API void vx_a11y_tree_destroy(vx_a11y_tree *tree);

/* Root node (role WINDOW), owned by the tree. */
VX_A11Y_API vx_a11y_node *vx_a11y_tree_root(vx_a11y_tree *tree);
VX_A11Y_API size_t vx_a11y_tree_node_count(const vx_a11y_tree *tree);

/* Creates a child owned by the tree. */
VX_A11Y_API vx_result vx_a11y_node_add_child(vx_a11y_node *parent,
                                             uint32_t role,
                                             vx_a11y_node **out_child);

VX_A11Y_API vx_a11y_node_id vx_a11y_node_get_id(const vx_a11y_node *node);
VX_A11Y_API uint32_t vx_a11y_node_get_role(const vx_a11y_node *node);
VX_A11Y_API vx_result vx_a11y_node_set_label(vx_a11y_node *node,
                                             const char *label_utf8);
/* Copies the label into `buffer` (NUL-terminated, truncated). Returns the
 * full label length in bytes. */
VX_A11Y_API size_t vx_a11y_node_get_label(const vx_a11y_node *node,
                                          char *buffer, size_t buffer_size);
/* Logical pixels relative to the window client area. */
VX_A11Y_API vx_result vx_a11y_node_set_bounds(vx_a11y_node *node,
                                              const vx_rect *bounds);
VX_A11Y_API vx_result vx_a11y_node_set_state(vx_a11y_node *node,
                                             uint32_t state_flags);
VX_A11Y_API uint32_t vx_a11y_node_get_state(const vx_a11y_node *node);
/* Declare that `node` supports `action` (enum vx_a11y_action). */
VX_A11Y_API vx_result vx_a11y_node_add_action(vx_a11y_node *node,
                                              uint32_t action);
VX_A11Y_API bool vx_a11y_node_supports_action(const vx_a11y_node *node,
                                              uint32_t action);

/* Keyboard focus for the whole tree; 0 clears it. */
VX_A11Y_API vx_result vx_a11y_tree_set_focus(vx_a11y_tree *tree,
                                             vx_a11y_node_id node_id);
VX_A11Y_API vx_a11y_node_id vx_a11y_tree_get_focus(const vx_a11y_tree *tree);

VX_A11Y_API vx_result vx_a11y_tree_set_action_handler(vx_a11y_tree *tree,
                                                      vx_a11y_action_fn handler,
                                                      void *userdata);

/* PHASE 0 PLACEHOLDER. Phase 2: bind the tree to a native window through the AccessKit platform
 * adapter. Returns VX_ERROR_NOT_IMPLEMENTED in Phase 0. */
VX_A11Y_API vx_result vx_a11y_tree_attach(vx_a11y_tree *tree,
                                          const vx_surface_desc *surface);

/* PHASE 0 PLACEHOLDER. Phase 2: push pending changes as an AccessKit tree update. Returns
 * VX_ERROR_NOT_IMPLEMENTED in Phase 0. */
VX_A11Y_API vx_result vx_a11y_tree_publish(vx_a11y_tree *tree);

VX_EXTERN_C_END

#endif /* VEXEL_A11Y_H */
