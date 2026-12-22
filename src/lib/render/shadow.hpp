// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Analytic Gaussian shadow of a rounded rectangle (after Evan Wallace,
// "Fast rounded rectangle shadows"): exact erf integral along x, 4-tap
// quadrature along y. The Vulkan fragment shader uses the same formula, so
// CPU and GPU shadows match. Private to miyov-render.

#pragma once

#include <algorithm>
#include <cmath>

namespace miyov::render::shadow {

inline float erf_approx(float x) {
    const float s = x < 0.0f ? -1.0f : 1.0f;
    const float a = std::fabs(x);
    float t = 1.0f + (0.278393f + (0.230389f + 0.078108f * (a * a)) * a) * a;
    t *= t;
    return s - s / (t * t);
}

inline float gaussian(float x, float sigma) {
    constexpr float kInvSqrt2Pi = 0.3989422804f;
    return std::exp(-(x * x) / (2.0f * sigma * sigma)) * kInvSqrt2Pi / sigma;
}

inline float box_shadow_x(float x, float y, float sigma, float corner, float half_w, float half_h) {
    const float delta = std::min(half_h - corner - std::fabs(y), 0.0f);
    const float curved = half_w - corner + std::sqrt(std::max(0.0f, corner * corner - delta * delta));
    const float k = 0.70710678f / sigma;
    const float lo = 0.5f + 0.5f * erf_approx((x - curved) * k);
    const float hi = 0.5f + 0.5f * erf_approx((x + curved) * k);
    return hi - lo;
}

// Blur of a 1-D segment [-half, half] at t: the exact factor of a sharp
// rectangle's Gaussian shadow along one axis.
inline float segment(float t, float half, float sigma) {
    const float k = 0.70710678f / sigma;
    return 0.5f * (erf_approx((t + half) * k) - erf_approx((t - half) * k));
}

// Coverage (0..1) at point (px, py) relative to the rect center, for a rect of
// half size (half_w, half_h) with corner radius `corner`, blurred by `sigma`.
inline float rounded_box_shadow(float px, float py, float half_w, float half_h, float corner,
                                float sigma) {
    const float low = py - half_h;
    const float high = py + half_h;
    const float start = std::clamp(-3.0f * sigma, low, high);
    const float end = std::clamp(3.0f * sigma, low, high);
    const float step = (end - start) / 4.0f;
    float y = start + step * 0.5f;
    float value = 0.0f;
    for (int i = 0; i < 4; ++i) {
        value += box_shadow_x(px, py - y, sigma, corner, half_w, half_h) * gaussian(y, sigma) * step;
        y += step;
    }
    return std::clamp(value, 0.0f, 1.0f);
}

} // namespace miyov::render::shadow
