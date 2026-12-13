// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Private to vexel-layout. Never include from other modules or src/framework.
//
//   layout.cpp   public C API, tree, styles, dirty propagation
//   solver.cpp   Flexbox and Grid algorithms, measurement cache

#pragma once

#include "vexel/layout.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace vexel::layout {

// Limits that keep every intermediate value finite and every allocation
// bounded, whatever the input (the fuzz tests rely on this).
constexpr float kMaxCoordinate = 1.0e7f;
constexpr int32_t kMaxGridLine = 10000;
constexpr size_t kMaxTracks = 1024;

// One cached measurement: the border-box size returned for these inputs.
// NaN components mean "unknown", INFINITY "unconstrained".
struct CacheEntry {
    float known_w;
    float known_h;
    float avail_w;
    float avail_h;
    float basis_w;
    float basis_h;
    float out_w;
    float out_h;
    uint32_t ignore; // style sizes ignored (content size), see solver.cpp
};

bool style_valid(const vx_layout_style &s);

} // namespace vexel::layout

struct vx_layout_node {
    vx_layout_style style{};
    vx_layout_node *parent = nullptr; // non-owning back reference
    std::vector<std::unique_ptr<vx_layout_node>> children;
    std::vector<vx_grid_track> grid_columns;
    std::vector<vx_grid_track> grid_rows;
    vx_measure_fn measure = nullptr;
    void *measure_userdata = nullptr;
    vx_rect frame{0.0f, 0.0f, 0.0f, 0.0f};
    bool dirty = true;

    // Measurement cache, cleared when the node or a descendant changes.
    std::vector<vexel::layout::CacheEntry> cache;
    // Last full layout: children frames are valid for exactly these inputs
    // (out_w/out_h hold the border-box size it produced).
    bool has_layout = false;
    vexel::layout::CacheEntry layout_key{};

    // Root only: counters of the last vx_layout_compute().
    uint32_t stats_measure_calls = 0;
    uint32_t stats_solves = 0;
};

namespace vexel::layout {
void solve_root(vx_layout_node &root, vx_size available);
} // namespace vexel::layout
