// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-layout: public C API, node tree (ownership, styles, dirty
// tracking) and the measurement cache. The Flexbox and Grid algorithms are
// in solver.cpp.

#include "layout_impl.hpp"
#include <miyov_abi.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <new>

namespace miyov::layout {

bool style_valid(const mv_layout_style &s) {
    auto dim_ok = [](const mv_dimension &d) {
        return d.unit <= MV_UNIT_PERCENT && (d.unit == MV_UNIT_AUTO || std::isfinite(d.value));
    };
    auto edges_ok = [](const mv_edges &e, bool allow_negative) {
        const float v[4] = {e.left, e.top, e.right, e.bottom};
        for (float x : v) {
            if (!std::isfinite(x) || (!allow_negative && x < 0.0f) || std::fabs(x) > kMaxCoordinate) {
                return false;
            }
        }
        return true;
    };
    auto track_ok = [](const mv_grid_track &t) {
        return t.min.unit <= MV_TRACK_MAX_CONTENT && t.max.unit <= MV_TRACK_MAX_CONTENT &&
               std::isfinite(t.min.value) && std::isfinite(t.max.value) && t.min.value >= 0.0f &&
               t.max.value >= 0.0f && t.min.value <= kMaxCoordinate && t.max.value <= kMaxCoordinate;
    };
    const float factors[5] = {s.flex_grow, s.flex_shrink, s.row_gap, s.column_gap, s.aspect_ratio};
    for (float f : factors) {
        if (!std::isfinite(f) || f < 0.0f || f > kMaxCoordinate) {
            return false;
        }
    }
    const mv_dimension *dims[] = {&s.width,     &s.height,     &s.min_width,  &s.min_height,
                                  &s.max_width, &s.max_height, &s.flex_basis, &s.inset_left,
                                  &s.inset_top, &s.inset_right, &s.inset_bottom};
    for (const mv_dimension *d : dims) {
        if (!dim_ok(*d) || std::fabs(d->value) > kMaxCoordinate) {
            return false;
        }
    }
    return s.display <= MV_DISPLAY_NONE && s.position <= MV_POSITION_ABSOLUTE &&
           s.direction <= MV_FLEX_COLUMN_REVERSE && s.wrap <= MV_FLEX_WRAP_REVERSE &&
           s.justify_content <= MV_ALIGN_SPACE_EVENLY && s.align_items <= MV_ALIGN_SPACE_EVENLY &&
           s.align_self <= MV_ALIGN_SPACE_EVENLY && s.align_content <= MV_ALIGN_SPACE_EVENLY &&
           s.justify_items <= MV_ALIGN_SPACE_EVENLY && s.justify_self <= MV_ALIGN_SPACE_EVENLY &&
           s.grid_auto_flow <= MV_GRID_FLOW_COLUMN && s.margin_auto <= 0xFU &&
           edges_ok(s.padding, false) && edges_ok(s.border, false) && edges_ok(s.margin, true) &&
           track_ok(s.grid_auto_columns) && track_ok(s.grid_auto_rows) &&
           s.grid_column_start >= -kMaxGridLine && s.grid_column_start <= kMaxGridLine &&
           s.grid_row_start >= -kMaxGridLine && s.grid_row_start <= kMaxGridLine &&
           s.grid_column_span <= static_cast<uint32_t>(kMaxGridLine) &&
           s.grid_row_span <= static_cast<uint32_t>(kMaxGridLine);
}

} // namespace miyov::layout


extern "C" {

mv_result mv_layout_style_init(mv_layout_style *out_style, uint32_t struct_size) {
    if (out_style == nullptr || struct_size < miyov::abi::V01Size<mv_layout_style>::value) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    mv_layout_style initial{};
    initial.display = MV_DISPLAY_FLEX;
    initial.position = MV_POSITION_RELATIVE;
    initial.direction = MV_FLEX_ROW;
    initial.wrap = MV_FLEX_NOWRAP;
    initial.justify_content = MV_ALIGN_AUTO; // CSS "normal"
    initial.align_items = MV_ALIGN_AUTO;
    initial.align_self = MV_ALIGN_AUTO;
    initial.align_content = MV_ALIGN_AUTO;
    initial.justify_items = MV_ALIGN_AUTO;
    initial.justify_self = MV_ALIGN_AUTO;
    initial.flex_grow = 0.0f;
    initial.flex_shrink = 1.0f;
    initial.grid_column_span = 1;
    initial.grid_row_span = 1;
    initial.grid_auto_columns = mv_grid_track{{0.0f, MV_TRACK_AUTO}, {0.0f, MV_TRACK_AUTO}};
    initial.grid_auto_rows = mv_grid_track{{0.0f, MV_TRACK_AUTO}, {0.0f, MV_TRACK_AUTO}};
    out_style->struct_size = struct_size;
    miyov::abi::write(out_style, initial);
    return MV_OK;
}

mv_result mv_layout_node_create(mv_layout_node **out_node) {
    if (out_node == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    std::unique_ptr<mv_layout_node> node(new (std::nothrow) mv_layout_node());
    if (!node) {
        *out_node = nullptr;
        return MV_ERROR_OUT_OF_MEMORY;
    }
    mv_layout_style_init(&node->style, sizeof(node->style));
    *out_node = node.release(); // ownership passes to the caller
    return MV_OK;
}

void mv_layout_node_destroy(mv_layout_node *node) {
    if (node == nullptr) {
        return;
    }
    if (node->parent != nullptr) {
        auto &siblings = node->parent->children;
        auto it = std::find_if(siblings.begin(), siblings.end(),
                               [node](const auto &c) { return c.get() == node; });
        if (it != siblings.end()) {
            mv_layout_node_mark_dirty(node->parent);
            siblings.erase(it); // unique_ptr frees node and its subtree
            return;
        }
    }
    std::unique_ptr<mv_layout_node> owner(node);
}

mv_result mv_layout_node_set_style(mv_layout_node *node, const mv_layout_style *style) {
    mv_layout_style given;
    if (!miyov::abi::read(style, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    style = &given;
    if (node == nullptr ||
        !miyov::layout::style_valid(*style)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    node->style = *style;
    node->style.struct_size = sizeof(mv_layout_style);
    mv_layout_node_mark_dirty(node);
    return MV_OK;
}

mv_result mv_layout_node_get_style(const mv_layout_node *node, mv_layout_style *out_style) {
    if (node == nullptr || !miyov::abi::write(out_style, node->style)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return MV_OK;
}

mv_result mv_layout_node_set_measure(mv_layout_node *node, mv_measure_fn measure,
                                     void *userdata) {
    if (node == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    node->measure = measure;
    node->measure_userdata = userdata;
    mv_layout_node_mark_dirty(node);
    return MV_OK;
}

void *mv_layout_node_get_measure_userdata(const mv_layout_node *node) {
    return node != nullptr ? node->measure_userdata : nullptr;
}

mv_result mv_layout_node_set_grid_template(mv_layout_node *node, uint32_t axis,
                                           const mv_grid_track *tracks, size_t count) {
    if (node == nullptr || axis > MV_GRID_ROWS || (tracks == nullptr && count != 0) ||
        count > miyov::layout::kMaxTracks) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i) {
        const mv_grid_track &t = tracks[i];
        if (t.min.unit > MV_TRACK_MAX_CONTENT || t.max.unit > MV_TRACK_MAX_CONTENT ||
            !std::isfinite(t.min.value) || !std::isfinite(t.max.value) || t.min.value < 0.0f ||
            t.max.value < 0.0f || t.min.value > miyov::layout::kMaxCoordinate ||
            t.max.value > miyov::layout::kMaxCoordinate) {
            return MV_ERROR_INVALID_ARGUMENT;
        }
    }
    try {
        auto &dst = axis == MV_GRID_COLUMNS ? node->grid_columns : node->grid_rows;
        dst.assign(tracks, tracks + count);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    mv_layout_node_mark_dirty(node);
    return MV_OK;
}

mv_result mv_layout_node_insert_child(mv_layout_node *parent, mv_layout_node *child,
                                      size_t index) {
    if (parent == nullptr || child == nullptr || parent == child ||
        index > parent->children.size()) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (child->parent != nullptr) {
        return MV_ERROR_INVALID_STATE;
    }
    for (const mv_layout_node *a = parent; a != nullptr; a = a->parent) {
        if (a == child) {
            return MV_ERROR_INVALID_ARGUMENT; // would create a cycle
        }
    }
    try {
        parent->children.reserve(parent->children.size() + 1);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    // Takes ownership; cannot throw after reserve.
    parent->children.emplace(parent->children.begin() + static_cast<ptrdiff_t>(index), child);
    child->parent = parent;
    mv_layout_node_mark_dirty(parent);
    return MV_OK;
}

mv_result mv_layout_node_append_child(mv_layout_node *parent, mv_layout_node *child) {
    if (parent == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return mv_layout_node_insert_child(parent, child, parent->children.size());
}

mv_result mv_layout_node_remove_child(mv_layout_node *parent, mv_layout_node *child) {
    if (parent == nullptr || child == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    auto it = std::find_if(parent->children.begin(), parent->children.end(),
                           [child](const auto &c) { return c.get() == child; });
    if (it == parent->children.end()) {
        return MV_ERROR_NOT_FOUND;
    }
    (void)it->release(); // ownership returns to the caller
    parent->children.erase(it);
    child->parent = nullptr;
    mv_layout_node_mark_dirty(parent);
    mv_layout_node_mark_dirty(child);
    return MV_OK;
}

size_t mv_layout_node_child_count(const mv_layout_node *node) {
    return node != nullptr ? node->children.size() : 0U;
}

mv_layout_node *mv_layout_node_child_at(const mv_layout_node *node, size_t index) {
    if (node == nullptr || index >= node->children.size()) {
        return nullptr;
    }
    return node->children[index].get();
}

mv_layout_node *mv_layout_node_parent(const mv_layout_node *node) {
    return node != nullptr ? node->parent : nullptr;
}

void mv_layout_node_mark_dirty(mv_layout_node *node) {
    for (; node != nullptr; node = node->parent) {
        node->dirty = true;
        node->cache.clear();
        node->has_layout = false;
    }
}

bool mv_layout_node_is_dirty(const mv_layout_node *node) {
    return node != nullptr && node->dirty;
}

mv_result mv_layout_compute(mv_layout_node *root, mv_size available) {
    if (root == nullptr || root->parent != nullptr || std::isnan(available.width) || std::isnan(available.height) ||
        available.width < 0.0f || available.height < 0.0f) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    try {
        miyov::layout::solve_root(*root, available);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_result mv_layout_node_get_frame(const mv_layout_node *node, mv_rect *out_frame) {
    if (node == nullptr || out_frame == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    *out_frame = node->frame;
    return MV_OK;
}

mv_result mv_layout_get_last_stats(const mv_layout_node *root, uint32_t *out_measure_calls,
                                   uint32_t *out_node_solves) {
    if (root == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (out_measure_calls != nullptr) {
        *out_measure_calls = root->stats_measure_calls;
    }
    if (out_node_solves != nullptr) {
        *out_node_solves = root->stats_solves;
    }
    return MV_OK;
}

} // extern "C"
