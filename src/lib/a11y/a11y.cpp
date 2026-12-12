// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-a11y: in-memory accessibility node tree shaped like AccessKit's.
// Phase 2 publishes it to Windows UI Automation and Linux AT-SPI through the
// AccessKit C bridge; attach/publish are stubs until then.

#include "vexel/a11y.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <vector>

struct vx_a11y_node {
    vx_a11y_tree *tree = nullptr; // non-owning back reference
    vx_a11y_node_id id = 0;
    uint32_t role = VX_A11Y_ROLE_UNKNOWN;
    std::string label;
    vx_rect bounds{0.0f, 0.0f, 0.0f, 0.0f};
    uint32_t state = 0;
    uint32_t actions = 0; // bit per enum vx_a11y_action
    std::vector<vx_a11y_node *> children; // non-owning; the tree owns nodes
};

struct vx_a11y_tree {
    std::vector<std::unique_ptr<vx_a11y_node>> nodes; // nodes[0] is the root
    vx_a11y_node_id next_id = 1;
    vx_a11y_node_id focus = 0;
    vx_a11y_action_fn action_handler = nullptr;
    void *action_userdata = nullptr;
};

extern "C" {

vx_result vx_a11y_tree_create(vx_a11y_tree **out_tree) {
    if (out_tree == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    *out_tree = nullptr;
    try {
        auto tree = std::make_unique<vx_a11y_tree>();
        auto root = std::make_unique<vx_a11y_node>();
        root->tree = tree.get();
        root->id = tree->next_id++;
        root->role = VX_A11Y_ROLE_WINDOW;
        tree->nodes.push_back(std::move(root));
        *out_tree = tree.release(); // ownership passes to the caller
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    return VX_OK;
}

void vx_a11y_tree_destroy(vx_a11y_tree *tree) { std::unique_ptr<vx_a11y_tree> owner(tree); }

vx_a11y_node *vx_a11y_tree_root(vx_a11y_tree *tree) {
    return tree != nullptr ? tree->nodes.front().get() : nullptr;
}

vx_result vx_a11y_node_add_child(vx_a11y_node *parent, uint32_t role, vx_a11y_node **out_child) {
    if (out_child != nullptr) {
        *out_child = nullptr;
    }
    if (parent == nullptr || role > VX_A11Y_ROLE_COMBO_BOX) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    vx_a11y_tree *tree = parent->tree;
    try {
        auto child = std::make_unique<vx_a11y_node>();
        child->tree = tree;
        child->id = tree->next_id++;
        child->role = role;
        parent->children.reserve(parent->children.size() + 1);
        tree->nodes.push_back(std::move(child));
        vx_a11y_node *raw = tree->nodes.back().get();
        parent->children.push_back(raw); // cannot throw after reserve
        if (out_child != nullptr) {
            *out_child = raw;
        }
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    return VX_OK;
}

vx_a11y_node_id vx_a11y_node_get_id(const vx_a11y_node *node) {
    return node != nullptr ? node->id : 0;
}

uint32_t vx_a11y_node_get_role(const vx_a11y_node *node) {
    return node != nullptr ? node->role : static_cast<uint32_t>(VX_A11Y_ROLE_UNKNOWN);
}

vx_result vx_a11y_node_set_label(vx_a11y_node *node, const char *label_utf8) {
    if (node == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    try {
        node->label = label_utf8 != nullptr ? label_utf8 : "";
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    return VX_OK;
}

size_t vx_a11y_node_get_label(const vx_a11y_node *node, char *buffer, size_t buffer_size) {
    if (node == nullptr) {
        return 0;
    }
    if (buffer != nullptr && buffer_size > 0) {
        const size_t n = std::min(node->label.size(), buffer_size - 1);
        std::memcpy(buffer, node->label.data(), n);
        buffer[n] = '\0';
    }
    return node->label.size();
}

vx_result vx_a11y_node_set_bounds(vx_a11y_node *node, const vx_rect *bounds) {
    if (node == nullptr || bounds == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    node->bounds = *bounds;
    return VX_OK;
}

vx_result vx_a11y_node_set_state(vx_a11y_node *node, uint32_t state_flags) {
    if (node == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    node->state = state_flags;
    return VX_OK;
}

uint32_t vx_a11y_node_get_state(const vx_a11y_node *node) {
    return node != nullptr ? node->state : 0U;
}

size_t vx_a11y_tree_node_count(const vx_a11y_tree *tree) {
    return tree != nullptr ? tree->nodes.size() : 0U;
}

vx_result vx_a11y_node_add_action(vx_a11y_node *node, uint32_t action) {
    if (node == nullptr || action > VX_A11Y_ACTION_SHOW_CONTEXT_MENU) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    node->actions |= 1U << action;
    return VX_OK;
}

bool vx_a11y_node_supports_action(const vx_a11y_node *node, uint32_t action) {
    return node != nullptr && action <= VX_A11Y_ACTION_SHOW_CONTEXT_MENU &&
           (node->actions & (1U << action)) != 0U;
}

vx_result vx_a11y_tree_set_focus(vx_a11y_tree *tree, vx_a11y_node_id node_id) {
    if (tree == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (node_id != 0) {
        const bool exists = std::any_of(tree->nodes.begin(), tree->nodes.end(),
                                        [node_id](const auto &n) { return n->id == node_id; });
        if (!exists) {
            return VX_ERROR_NOT_FOUND;
        }
    }
    tree->focus = node_id;
    return VX_OK;
}

vx_a11y_node_id vx_a11y_tree_get_focus(const vx_a11y_tree *tree) {
    return tree != nullptr ? tree->focus : 0U;
}

vx_result vx_a11y_tree_set_action_handler(vx_a11y_tree *tree, vx_a11y_action_fn handler,
                                          void *userdata) {
    if (tree == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    tree->action_handler = handler;
    tree->action_userdata = userdata;
    return VX_OK;
}

vx_result vx_a11y_tree_attach(vx_a11y_tree *tree, const vx_surface_desc *surface) {
    if (tree == nullptr || surface == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    return VX_ERROR_NOT_IMPLEMENTED; // PHASE 0 PLACEHOLDER: real implementation in Phase 2 (AccessKit platform adapter)
}

vx_result vx_a11y_tree_publish(vx_a11y_tree *tree) {
    if (tree == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    return VX_ERROR_NOT_IMPLEMENTED; // PHASE 0 PLACEHOLDER: real implementation in Phase 2 (accesskit_tree_update)
}

} // extern "C"
