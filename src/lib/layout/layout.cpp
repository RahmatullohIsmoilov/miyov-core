// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-layout: Phase 0 node tree (ownership, styles, dirty tracking).
// The Flexbox/Grid constraint solver is Phase 2; vx_layout_compute()
// validates its input and returns VX_ERROR_NOT_IMPLEMENTED until then.

#include "vexel/layout.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <new>
#include <vector>

struct vx_layout_node {
    vx_layout_style style{};
    vx_layout_node *parent = nullptr; // non-owning back reference
    std::vector<std::unique_ptr<vx_layout_node>> children;
    vx_measure_fn measure = nullptr;
    void *measure_userdata = nullptr;
    vx_rect frame{0.0f, 0.0f, 0.0f, 0.0f};
    bool dirty = true;
};

extern "C" {

void vx_layout_style_init(vx_layout_style *out_style) {
    if (out_style == nullptr) {
        return;
    }
    *out_style = vx_layout_style{};
    out_style->struct_size = sizeof(vx_layout_style);
    out_style->display = VX_DISPLAY_FLEX;
    out_style->direction = VX_FLEX_ROW;
    out_style->justify_content = VX_ALIGN_START;
    out_style->align_items = VX_ALIGN_STRETCH;
    out_style->flex_grow = 0.0f;
    out_style->flex_shrink = 1.0f;
}

vx_result vx_layout_node_create(vx_layout_node **out_node) {
    if (out_node == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    std::unique_ptr<vx_layout_node> node(new (std::nothrow) vx_layout_node());
    if (!node) {
        *out_node = nullptr;
        return VX_ERROR_OUT_OF_MEMORY;
    }
    vx_layout_style_init(&node->style);
    *out_node = node.release(); // ownership passes to the caller
    return VX_OK;
}

void vx_layout_node_destroy(vx_layout_node *node) {
    if (node == nullptr) {
        return;
    }
    if (node->parent != nullptr) {
        auto &siblings = node->parent->children;
        auto it = std::find_if(siblings.begin(), siblings.end(),
                               [node](const auto &c) { return c.get() == node; });
        if (it != siblings.end()) {
            node->parent->dirty = true;
            siblings.erase(it); // unique_ptr frees node and its subtree
            return;
        }
    }
    std::unique_ptr<vx_layout_node> owner(node);
}

vx_result vx_layout_node_set_style(vx_layout_node *node, const vx_layout_style *style) {
    if (node == nullptr || style == nullptr || style->struct_size < sizeof(vx_layout_style)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    node->style = *style;
    node->style.struct_size = sizeof(vx_layout_style);
    vx_layout_node_mark_dirty(node);
    return VX_OK;
}

vx_result vx_layout_node_get_style(const vx_layout_node *node, vx_layout_style *out_style) {
    if (node == nullptr || out_style == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    *out_style = node->style;
    return VX_OK;
}

vx_result vx_layout_node_set_measure(vx_layout_node *node, vx_measure_fn measure,
                                     void *userdata) {
    if (node == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    node->measure = measure;
    node->measure_userdata = userdata;
    vx_layout_node_mark_dirty(node);
    return VX_OK;
}

vx_result vx_layout_node_append_child(vx_layout_node *parent, vx_layout_node *child) {
    if (parent == nullptr || child == nullptr || parent == child) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (child->parent != nullptr) {
        return VX_ERROR_INVALID_STATE;
    }
    for (const vx_layout_node *a = parent; a != nullptr; a = a->parent) {
        if (a == child) {
            return VX_ERROR_INVALID_ARGUMENT; // would create a cycle
        }
    }
    try {
        parent->children.reserve(parent->children.size() + 1);
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    parent->children.emplace_back(child); // takes ownership; cannot throw now
    child->parent = parent;
    vx_layout_node_mark_dirty(parent);
    return VX_OK;
}

vx_result vx_layout_node_remove_child(vx_layout_node *parent, vx_layout_node *child) {
    if (parent == nullptr || child == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    auto it = std::find_if(parent->children.begin(), parent->children.end(),
                           [child](const auto &c) { return c.get() == child; });
    if (it == parent->children.end()) {
        return VX_ERROR_NOT_FOUND;
    }
    (void)it->release(); // ownership returns to the caller
    parent->children.erase(it);
    child->parent = nullptr;
    vx_layout_node_mark_dirty(parent);
    return VX_OK;
}

size_t vx_layout_node_child_count(const vx_layout_node *node) {
    return node != nullptr ? node->children.size() : 0U;
}

vx_layout_node *vx_layout_node_child_at(const vx_layout_node *node, size_t index) {
    if (node == nullptr || index >= node->children.size()) {
        return nullptr;
    }
    return node->children[index].get();
}

void vx_layout_node_mark_dirty(vx_layout_node *node) {
    for (; node != nullptr; node = node->parent) {
        node->dirty = true;
    }
}

bool vx_layout_node_is_dirty(const vx_layout_node *node) {
    return node != nullptr && node->dirty;
}

vx_result vx_layout_compute(vx_layout_node *root, vx_size available) {
    if (root == nullptr || std::isnan(available.width) || std::isnan(available.height) ||
        available.width < 0.0f || available.height < 0.0f) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    return VX_ERROR_NOT_IMPLEMENTED; // PHASE 0 PLACEHOLDER: real implementation in Phase 2 (Flexbox/Grid solver)
}

vx_result vx_layout_node_get_frame(const vx_layout_node *node, vx_rect *out_frame) {
    if (node == nullptr || out_frame == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    *out_frame = node->frame;
    return VX_OK;
}

} // extern "C"
