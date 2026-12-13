// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-layout: public C API, node tree (ownership, styles, dirty
// tracking) and the measurement cache. The Flexbox and Grid algorithms are
// in solver.cpp.

#include "layout_impl.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <new>

namespace vexel::layout {

bool style_valid(const vx_layout_style &s) {
    auto dim_ok = [](const vx_dimension &d) {
        return d.unit <= VX_UNIT_PERCENT && (d.unit == VX_UNIT_AUTO || std::isfinite(d.value));
    };
    auto edges_ok = [](const vx_edges &e, bool allow_negative) {
        const float v[4] = {e.left, e.top, e.right, e.bottom};
        for (float x : v) {
            if (!std::isfinite(x) || (!allow_negative && x < 0.0f) || std::fabs(x) > kMaxCoordinate) {
                return false;
            }
        }
        return true;
    };
    auto track_ok = [](const vx_grid_track &t) {
        return t.min.unit <= VX_TRACK_MAX_CONTENT && t.max.unit <= VX_TRACK_MAX_CONTENT &&
               std::isfinite(t.min.value) && std::isfinite(t.max.value) && t.min.value >= 0.0f &&
               t.max.value >= 0.0f && t.min.value <= kMaxCoordinate && t.max.value <= kMaxCoordinate;
    };
    const float factors[5] = {s.flex_grow, s.flex_shrink, s.row_gap, s.column_gap, s.aspect_ratio};
    for (float f : factors) {
        if (!std::isfinite(f) || f < 0.0f || f > kMaxCoordinate) {
            return false;
        }
    }
    const vx_dimension *dims[] = {&s.width,     &s.height,     &s.min_width,  &s.min_height,
                                  &s.max_width, &s.max_height, &s.flex_basis, &s.inset_left,
                                  &s.inset_top, &s.inset_right, &s.inset_bottom};
    for (const vx_dimension *d : dims) {
        if (!dim_ok(*d) || std::fabs(d->value) > kMaxCoordinate) {
            return false;
        }
    }
    return s.display <= VX_DISPLAY_NONE && s.position <= VX_POSITION_ABSOLUTE &&
           s.direction <= VX_FLEX_COLUMN_REVERSE && s.wrap <= VX_FLEX_WRAP_REVERSE &&
           s.justify_content <= VX_ALIGN_SPACE_EVENLY && s.align_items <= VX_ALIGN_SPACE_EVENLY &&
           s.align_self <= VX_ALIGN_SPACE_EVENLY && s.align_content <= VX_ALIGN_SPACE_EVENLY &&
           s.justify_items <= VX_ALIGN_SPACE_EVENLY && s.justify_self <= VX_ALIGN_SPACE_EVENLY &&
           s.grid_auto_flow <= VX_GRID_FLOW_COLUMN && s.margin_auto <= 0xFU &&
           edges_ok(s.padding, false) && edges_ok(s.border, false) && edges_ok(s.margin, true) &&
           track_ok(s.grid_auto_columns) && track_ok(s.grid_auto_rows) &&
           s.grid_column_start >= -kMaxGridLine && s.grid_column_start <= kMaxGridLine &&
           s.grid_row_start >= -kMaxGridLine && s.grid_row_start <= kMaxGridLine &&
           s.grid_column_span <= static_cast<uint32_t>(kMaxGridLine) &&
           s.grid_row_span <= static_cast<uint32_t>(kMaxGridLine);
}

} // namespace vexel::layout


extern "C" {

void vx_layout_style_init(vx_layout_style *out_style) {
    if (out_style == nullptr) {
        return;
    }
    *out_style = vx_layout_style{};
    out_style->struct_size = sizeof(vx_layout_style);
    out_style->display = VX_DISPLAY_FLEX;
    out_style->position = VX_POSITION_RELATIVE;
    out_style->direction = VX_FLEX_ROW;
    out_style->wrap = VX_FLEX_NOWRAP;
    out_style->justify_content = VX_ALIGN_AUTO; // CSS "normal"
    out_style->align_items = VX_ALIGN_AUTO;
    out_style->align_self = VX_ALIGN_AUTO;
    out_style->align_content = VX_ALIGN_AUTO;
    out_style->justify_items = VX_ALIGN_AUTO;
    out_style->justify_self = VX_ALIGN_AUTO;
    out_style->flex_grow = 0.0f;
    out_style->flex_shrink = 1.0f;
    out_style->grid_column_span = 1;
    out_style->grid_row_span = 1;
    out_style->grid_auto_columns = vx_grid_track{{0.0f, VX_TRACK_AUTO}, {0.0f, VX_TRACK_AUTO}};
    out_style->grid_auto_rows = vx_grid_track{{0.0f, VX_TRACK_AUTO}, {0.0f, VX_TRACK_AUTO}};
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
            vx_layout_node_mark_dirty(node->parent);
            siblings.erase(it); // unique_ptr frees node and its subtree
            return;
        }
    }
    std::unique_ptr<vx_layout_node> owner(node);
}

vx_result vx_layout_node_set_style(vx_layout_node *node, const vx_layout_style *style) {
    if (node == nullptr || style == nullptr || style->struct_size < sizeof(vx_layout_style) ||
        !vexel::layout::style_valid(*style)) {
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

void *vx_layout_node_get_measure_userdata(const vx_layout_node *node) {
    return node != nullptr ? node->measure_userdata : nullptr;
}

vx_result vx_layout_node_set_grid_template(vx_layout_node *node, uint32_t axis,
                                           const vx_grid_track *tracks, size_t count) {
    if (node == nullptr || axis > VX_GRID_ROWS || (tracks == nullptr && count != 0) ||
        count > vexel::layout::kMaxTracks) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i) {
        const vx_grid_track &t = tracks[i];
        if (t.min.unit > VX_TRACK_MAX_CONTENT || t.max.unit > VX_TRACK_MAX_CONTENT ||
            !std::isfinite(t.min.value) || !std::isfinite(t.max.value) || t.min.value < 0.0f ||
            t.max.value < 0.0f || t.min.value > vexel::layout::kMaxCoordinate ||
            t.max.value > vexel::layout::kMaxCoordinate) {
            return VX_ERROR_INVALID_ARGUMENT;
        }
    }
    try {
        auto &dst = axis == VX_GRID_COLUMNS ? node->grid_columns : node->grid_rows;
        dst.assign(tracks, tracks + count);
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    vx_layout_node_mark_dirty(node);
    return VX_OK;
}

vx_result vx_layout_node_insert_child(vx_layout_node *parent, vx_layout_node *child,
                                      size_t index) {
    if (parent == nullptr || child == nullptr || parent == child ||
        index > parent->children.size()) {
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
    // Takes ownership; cannot throw after reserve.
    parent->children.emplace(parent->children.begin() + static_cast<ptrdiff_t>(index), child);
    child->parent = parent;
    vx_layout_node_mark_dirty(parent);
    return VX_OK;
}

vx_result vx_layout_node_append_child(vx_layout_node *parent, vx_layout_node *child) {
    if (parent == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    return vx_layout_node_insert_child(parent, child, parent->children.size());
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
    vx_layout_node_mark_dirty(child);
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

vx_layout_node *vx_layout_node_parent(const vx_layout_node *node) {
    return node != nullptr ? node->parent : nullptr;
}

void vx_layout_node_mark_dirty(vx_layout_node *node) {
    for (; node != nullptr; node = node->parent) {
        node->dirty = true;
        node->cache.clear();
        node->has_layout = false;
    }
}

bool vx_layout_node_is_dirty(const vx_layout_node *node) {
    return node != nullptr && node->dirty;
}

vx_result vx_layout_compute(vx_layout_node *root, vx_size available) {
    if (root == nullptr || root->parent != nullptr || std::isnan(available.width) || std::isnan(available.height) ||
        available.width < 0.0f || available.height < 0.0f) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    try {
        vexel::layout::solve_root(*root, available);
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

vx_result vx_layout_get_last_stats(const vx_layout_node *root, uint32_t *out_measure_calls,
                                   uint32_t *out_node_solves) {
    if (root == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (out_measure_calls != nullptr) {
        *out_measure_calls = root->stats_measure_calls;
    }
    if (out_node_solves != nullptr) {
        *out_node_solves = root->stats_solves;
    }
    return VX_OK;
}

} // extern "C"
