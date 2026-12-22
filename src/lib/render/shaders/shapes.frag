// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-render Vulkan backend: analytic coverage for rounded rectangles,
// Gaussian rounded-rect shadows (same formula as shadow.hpp on the CPU) and
// linear gradients, and image blocks (glyphs). Output is premultiplied alpha.
// Regenerate shapes_spv.h with tools/compile_shaders.sh after editing.
#version 450

struct Shape {
    vec4 quad;
    vec4 rect;
    vec4 radii;
    vec4 color;
    vec4 params;
    vec4 grad;
};
struct Stop {
    vec4 color; // straight alpha
    vec4 offset;
};

layout(std430, set = 0, binding = 0) readonly buffer Shapes { Shape shapes[]; };
layout(std430, set = 0, binding = 1) readonly buffer Stops { Stop stops[]; };
// Image arena: glyph atlas pages and other images, rows 4-byte aligned.
layout(std430, set = 0, binding = 2) readonly buffer Images { uint image_words[]; };

layout(location = 0) flat in uint v_index;
layout(location = 0) out vec4 o_color;

float corner_radius(vec2 p, vec4 r) {
    return p.x < 0.0 ? (p.y < 0.0 ? r.x : r.w) : (p.y < 0.0 ? r.y : r.z);
}

float sd_round_box(vec2 p, vec2 half_size, float r) {
    vec2 q = abs(p) - half_size + r;
    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;
}

float erf_approx(float x) {
    float s = sign(x);
    float a = abs(x);
    float t = 1.0 + (0.278393 + (0.230389 + 0.078108 * (a * a)) * a) * a;
    t *= t;
    return s - s / (t * t);
}

float gaussian(float x, float sigma) {
    return exp(-(x * x) / (2.0 * sigma * sigma)) * 0.3989422804 / sigma;
}

float box_shadow_x(float x, float y, float sigma, float corner, vec2 h) {
    float delta = min(h.y - corner - abs(y), 0.0);
    float curved = h.x - corner + sqrt(max(0.0, corner * corner - delta * delta));
    float k = 0.70710678 / sigma;
    return (0.5 + 0.5 * erf_approx((x + curved) * k)) - (0.5 + 0.5 * erf_approx((x - curved) * k));
}

float rounded_box_shadow(vec2 p, vec2 h, float corner, float sigma) {
    float low = p.y - h.y;
    float high = p.y + h.y;
    float start = clamp(-3.0 * sigma, low, high);
    float end = clamp(3.0 * sigma, low, high);
    float step_size = (end - start) / 4.0;
    float y = start + step_size * 0.5;
    float value = 0.0;
    for (int i = 0; i < 4; ++i) {
        value += box_shadow_x(p.x, p.y - y, sigma, corner, h) * gaussian(y, sigma) * step_size;
        y += step_size;
    }
    return clamp(value, 0.0, 1.0);
}

vec4 gradient_color(Shape s, vec2 frag) {
    vec2 a = s.grad.xy;
    vec2 d = s.grad.zw - a;
    float len2 = dot(d, d);
    float t = len2 > 0.0 ? clamp(dot(frag - a, d) / len2, 0.0, 1.0) : 0.0;
    uint first = uint(s.params.z);
    uint count = uint(s.params.w);
    vec4 c = stops[first].color;
    if (t <= stops[first].offset.x) {
        c = stops[first].color;
    } else if (t >= stops[first + count - 1u].offset.x) {
        c = stops[first + count - 1u].color;
    } else {
        for (uint i = first; i + 1u < first + count; ++i) {
            float o0 = stops[i].offset.x;
            float o1 = stops[i + 1u].offset.x;
            if (t >= o0 && t <= o1) {
                float f = o1 > o0 ? (t - o0) / (o1 - o0) : 0.0;
                c = mix(stops[i].color, stops[i + 1u].color, f);
                break;
            }
        }
    }
    return vec4(c.rgb * c.a, c.a);
}

uint image_byte(uint base_word, uint byte_index) {
    uint w = image_words[base_word + (byte_index >> 2u)];
    return (w >> (8u * (byte_index & 3u))) & 255u;
}

// kind 3: one block of an image. rect = destination (physical pixels),
// grad.xy = source origin, params = (kind, format, word offset, stride),
// all exact integers in float.
vec4 image_color(Shape s, vec2 frag) {
    uint format = uint(s.params.y);
    uint base = uint(s.params.z);
    uint stride = uint(s.params.w);
    uvec2 src = uvec2(s.grad.xy + floor(frag - s.rect.xy));
    if (format == 0u) { // A8 coverage
        float cov = float(image_byte(base, src.y * stride + src.x)) / 255.0;
        return s.color * cov;
    }
    uint i = src.y * stride + src.x * 4u;
    if (format == 1u) { // LCD drawn as grayscale (max channel)
        float cov = float(image_byte(base, i + 3u)) / 255.0;
        return s.color * cov;
    }
    vec4 texel = vec4(float(image_byte(base, i)), float(image_byte(base, i + 1u)),
                      float(image_byte(base, i + 2u)), float(image_byte(base, i + 3u))) / 255.0;
    return texel * s.color.a; // premultiplied RGBA
}

void main() {
    Shape s = shapes[v_index];
    vec2 frag = gl_FragCoord.xy;
    if (uint(s.params.x) == 3u) {
        o_color = image_color(s, frag);
        return;
    }
    vec2 h = s.rect.zw * 0.5;
    vec2 p = frag - (s.rect.xy + h);
    uint kind = uint(s.params.x);
    if (kind == 1u) {
        float cov = rounded_box_shadow(p, h, corner_radius(p, s.radii), s.params.y);
        o_color = s.color * cov;
        return;
    }
    float d = sd_round_box(p, h, corner_radius(p, s.radii));
    float cov = clamp(0.5 - d, 0.0, 1.0);
    vec4 base = kind == 2u ? gradient_color(s, frag) : s.color;
    o_color = base * cov;
}
