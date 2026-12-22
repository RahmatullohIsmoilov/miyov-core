// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Private to miyov-layout. Never include from other modules or src/framework.
//
//   layout.cpp   public C API, tree, styles, dirty propagation
//   solver.cpp   Flexbox and Grid algorithms, measurement cache

#pragma once

#include "miyov/layout.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace miyov::layout {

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

bool style_valid(const mv_layout_style &s);

} // namespace miyov::layout

struct mv_layout_node {
    mv_layout_style style{};
    mv_layout_node *parent = nullptr; // non-owning back reference
    std::vector<std::unique_ptr<mv_layout_node>> children;
    std::vector<mv_grid_track> grid_columns;
    std::vector<mv_grid_track> grid_rows;
    mv_measure_fn measure = nullptr;
    void *measure_userdata = nullptr;
    mv_rect frame{0.0f, 0.0f, 0.0f, 0.0f};
    bool dirty = true;

    // Measurement cache, cleared when the node or a descendant changes.
    std::vector<miyov::layout::CacheEntry> cache;
    // Last full layout: children frames are valid for exactly these inputs
    // (out_w/out_h hold the border-box size it produced).
    bool has_layout = false;
    miyov::layout::CacheEntry layout_key{};

    // Root only: counters of the last mv_layout_compute().
    uint32_t stats_measure_calls = 0;
    uint32_t stats_solves = 0;
};

namespace miyov::layout {
void solve_root(mv_layout_node &root, mv_size available);
} // namespace miyov::layout
