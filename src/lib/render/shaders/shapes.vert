// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-render Vulkan backend: one instanced quad per shape. Positions are
// physical pixels; the quad covers the shape's antialiasing / blur reach.
// Regenerate shapes_spv.h with tools/compile_shaders.sh after editing.
#version 450

struct Shape {
    vec4 quad;   // x0, y0, x1, y1: area to shade
    vec4 rect;   // x, y, w, h: shape rectangle
    vec4 radii;  // top-left, top-right, bottom-right, bottom-left
    vec4 color;  // premultiplied (solid and shadow)
    vec4 params; // kind, sigma, first stop, stop count
    vec4 grad;   // start.xy, end.xy
};

layout(std430, set = 0, binding = 0) readonly buffer Shapes { Shape shapes[]; };
layout(push_constant) uniform Push { vec2 viewport; } pc;

layout(location = 0) flat out uint v_index;

void main() {
    const vec2 corners[6] = vec2[](vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(0.0, 1.0),
                                   vec2(0.0, 1.0), vec2(1.0, 0.0), vec2(1.0, 1.0));
    Shape s = shapes[gl_InstanceIndex];
    vec2 p = mix(s.quad.xy, s.quad.zw, corners[gl_VertexIndex]);
    v_index = uint(gl_InstanceIndex);
    gl_Position = vec4(p / pc.viewport * 2.0 - 1.0, 0.0, 1.0);
}
