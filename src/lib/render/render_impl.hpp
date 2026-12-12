// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Private to vexel-render. Never include from other modules or src/framework.

#pragma once

#include "vexel/render.h"

#include <cstdint>
#include <vector>

struct vx_canvas {
    uint32_t backend = VX_RENDER_BACKEND_SOFTWARE;
    vx_surface_desc surface{};
    std::vector<uint8_t> pixels; // RGBA8, tightly packed
    bool in_frame = false;
    vx_irect frame_damage{0, 0, 0, 0};
    std::vector<vx_irect> clip_stack; // physical pixels, already intersected
};

namespace vexel::render {

// Runs every registered render pass in `order`. Defined in render_pass.cpp.
vx_result run_render_passes(vx_canvas *canvas, const vx_irect &damage);

} // namespace vexel::render
