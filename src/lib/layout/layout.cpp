// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-layout: Phase 0 single-line flex solver.
//
// Supports: row/column (+ reverse), fixed/percent/auto sizes, min/max clamps,
// padding, margin, gap, flex-grow, justify-content (start/center/end/
// space-*), align-items (start/center/end/stretch) and leaf measure
// callbacks. Wrapping, shrink, baseline alignment and Grid arrive in Phase 2.

#include "vexel/layout.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <new>
#include <optional>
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

namespace {

std::optional<float> resolve(const vx_dimension &d, float parent) {
    switch (d.unit) {
    case VX_UNIT_POINTS:
        return d.value;
    case VX_UNIT_PERCENT:
        return std::isfinite(parent) ? std::optional<float>(parent * d.value / 100.0f)
                                     : std::nullopt;
    default:
        return std::nullopt;
    }
}

float clamp_dim(float v, const vx_dimension &min_d, const vx_dimension &max_d, float parent) {
    if (auto mx = resolve(max_d, parent)) {
        v = std::min(v, *mx);
    }
    if (auto mn = resolve(min_d, parent)) {
        v = std::max(v, *mn);
    }
    return std::max(v, 0.0f);
}

bool is_row(uint32_t dir) { return dir == VX_FLEX_ROW || dir == VX_FLEX_ROW_REVERSE; }
bool is_reverse(uint32_t dir) {
    return dir == VX_FLEX_ROW_REVERSE || dir == VX_FLEX_COLUMN_REVERSE;
}

float main_of(const vx_size &s, bool row) { return row ? s.width : s.height; }
float cross_of(const vx_size &s, bool row) { return row ? s.height : s.width; }

// Natural (content) size of a node, used when its size is AUTO.
vx_size intrinsic_size(vx_layout_node *node, vx_size available) {
    const vx_layout_style &s = node->style;
    const auto w = resolve(s.width, available.width);
    const auto h = resolve(s.height, available.height);
    vx_size result{w.value_or(0.0f), h.value_or(0.0f)};
    if (w && h) {
        return result;
    }

    vx_size content{0.0f, 0.0f};
    if (node->children.empty()) {
        if (node->measure != nullptr) {
            content = node->measure(node, available, node->measure_userdata);
        }
    } else {
        const bool row = is_row(s.direction);
        size_t visible = 0;
        for (const auto &child : node->children) {
            if (child->style.display == VX_DISPLAY_NONE) {
                continue;
            }
            ++visible;
            const vx_size cs = intrinsic_size(child.get(), available);
            const vx_edges &m = child->style.margin;
            const float cm = main_of(cs, row) + (row ? m.left + m.right : m.top + m.bottom);
            const float cc = cross_of(cs, row) + (row ? m.top + m.bottom : m.left + m.right);
            if (row) {
                content.width += cm;
                content.height = std::max(content.height, cc);
            } else {
                content.height += cm;
                content.width = std::max(content.width, cc);
            }
        }
        if (visible > 1) {
            const float gaps = s.gap * static_cast<float>(visible - 1);
            (row ? content.width : content.height) += gaps;
        }
    }
    const vx_edges &p = s.padding;
    if (!w) {
        result.width = content.width + p.left + p.right;
    }
    if (!h) {
        result.height = content.height + p.top + p.bottom;
    }
    result.width = clamp_dim(result.width, s.min_width, s.max_width, available.width);
    result.height = clamp_dim(result.height, s.min_height, s.max_height, available.height);
    return result;
}

// Lays out the children of `node`, whose own frame size is already final.
void layout_children(vx_layout_node *node) {
    const vx_layout_style &s = node->style;
    const bool row = is_row(s.direction);
    const vx_edges &p = s.padding;
    const vx_size inner{std::max(0.0f, node->frame.width - p.left - p.right),
                        std::max(0.0f, node->frame.height - p.top - p.bottom)};

    std::vector<vx_layout_node *> items;
    for (const auto &child : node->children) {
        child->dirty = false;
        if (child->style.display == VX_DISPLAY_NONE) {
            child->frame = vx_rect{0.0f, 0.0f, 0.0f, 0.0f};
            continue;
        }
        items.push_back(child.get());
    }
    if (is_reverse(s.direction)) {
        std::reverse(items.begin(), items.end());
    }

    // 1. Hypothetical sizes.
    std::vector<vx_size> sizes;
    sizes.reserve(items.size());
    float used_main = 0.0f;
    float total_grow = 0.0f;
    for (vx_layout_node *item : items) {
        vx_size sz = intrinsic_size(item, inner);
        if (auto basis = resolve(item->style.flex_basis, main_of(inner, row))) {
            (row ? sz.width : sz.height) = std::max(0.0f, *basis);
        }
        const vx_edges &m = item->style.margin;
        used_main += main_of(sz, row) + (row ? m.left + m.right : m.top + m.bottom);
        total_grow += std::max(0.0f, item->style.flex_grow);
        sizes.push_back(sz);
    }
    if (items.size() > 1) {
        used_main += s.gap * static_cast<float>(items.size() - 1);
    }

    // 2. Distribute free space to flex-grow items.
    float free_space = main_of(inner, row) - used_main;
    if (free_space > 0.0f && total_grow > 0.0f) {
        for (size_t i = 0; i < items.size(); ++i) {
            const float g = std::max(0.0f, items[i]->style.flex_grow);
            (row ? sizes[i].width : sizes[i].height) += free_space * g / total_grow;
        }
        free_space = 0.0f;
    }

    // 3. justify-content.
    float cursor = 0.0f;
    float between = s.gap;
    const float leftover = std::max(0.0f, free_space);
    const auto n = static_cast<float>(items.size());
    switch (s.justify_content) {
    case VX_ALIGN_CENTER:
        cursor = leftover * 0.5f;
        break;
    case VX_ALIGN_END:
        cursor = leftover;
        break;
    case VX_ALIGN_SPACE_BETWEEN:
        if (items.size() > 1) {
            between += leftover / (n - 1.0f);
        }
        break;
    case VX_ALIGN_SPACE_AROUND:
        if (!items.empty()) {
            cursor = leftover / n * 0.5f;
            between += leftover / n;
        }
        break;
    case VX_ALIGN_SPACE_EVENLY:
        if (!items.empty()) {
            cursor = leftover / (n + 1.0f);
            between += leftover / (n + 1.0f);
        }
        break;
    default:
        break;
    }

    // 4. Position along both axes, then recurse.
    for (size_t i = 0; i < items.size(); ++i) {
        vx_layout_node *item = items[i];
        const vx_edges &m = item->style.margin;
        const float m_start = row ? m.left : m.top;
        const float m_end = row ? m.right : m.bottom;
        const float c_start = row ? m.top : m.left;
        const float c_end = row ? m.bottom : m.right;
        const float cross_space = cross_of(inner, row) - c_start - c_end;

        float cross_size = cross_of(sizes[i], row);
        const vx_dimension &cross_dim = row ? item->style.height : item->style.width;
        const uint32_t align = s.align_items == VX_ALIGN_AUTO ? static_cast<uint32_t>(VX_ALIGN_STRETCH)
                                                              : s.align_items;
        if (align == VX_ALIGN_STRETCH && cross_dim.unit == VX_UNIT_AUTO) {
            cross_size = std::max(0.0f, cross_space);
        }
        float cross_pos = c_start;
        if (align == VX_ALIGN_CENTER) {
            cross_pos += (cross_space - cross_size) * 0.5f;
        } else if (align == VX_ALIGN_END) {
            cross_pos += cross_space - cross_size;
        }

        cursor += m_start;
        const float main_size = main_of(sizes[i], row);
        if (row) {
            item->frame = vx_rect{p.left + cursor, p.top + cross_pos, main_size, cross_size};
        } else {
            item->frame = vx_rect{p.left + cross_pos, p.top + cursor, cross_size, main_size};
        }
        cursor += main_size + m_end + between;
        layout_children(item);
    }
}

} // namespace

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
    if (style->display == VX_DISPLAY_GRID) {
        return VX_ERROR_NOT_IMPLEMENTED; // Phase 2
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
    try {
        const vx_layout_style &s = root->style;
        vx_size size = intrinsic_size(root, available);
        if (s.width.unit == VX_UNIT_AUTO && std::isfinite(available.width)) {
            size.width = clamp_dim(available.width, s.min_width, s.max_width, available.width);
        }
        if (s.height.unit == VX_UNIT_AUTO && std::isfinite(available.height)) {
            size.height = clamp_dim(available.height, s.min_height, s.max_height, available.height);
        }
        root->frame = vx_rect{0.0f, 0.0f, size.width, size.height};
        layout_children(root);
        root->dirty = false;
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    return VX_OK;
}

vx_result vx_layout_node_get_frame(const vx_layout_node *node, vx_rect *out_frame) {
    if (node == nullptr || out_frame == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    *out_frame = node->frame;
    return VX_OK;
}

} // extern "C"
