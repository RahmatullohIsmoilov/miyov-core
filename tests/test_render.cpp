// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Links ONLY vexel-render (+ vexel-base): software canvas primitives
// (rounded rects, gradients, shadows, clip stack), damage, DPI scaling and
// the vx_register_render_pass plugin hook. Pixel checks use the headless
// Blend2D backend so they are deterministic on every platform.

#include "vx_test.hpp"

#include <vexel/vexel.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

vx_canvas *make_canvas(int32_t w, int32_t h, float scale = 1.0f) {
    vx_canvas_desc d{};
    d.struct_size = sizeof(d);
    d.backend = VX_RENDER_BACKEND_AUTO;
    d.surface.struct_size = sizeof(vx_surface_desc);
    d.surface.kind = VX_SURFACE_HEADLESS;
    d.surface.pixel_width = w;
    d.surface.pixel_height = h;
    d.surface.dpi_scale = scale;
    vx_canvas *c = nullptr;
    VX_CHECK_EQ(vx_canvas_create(&d, &c), VX_OK);
    return c;
}

const uint8_t *pixel(const vx_canvas *c, int32_t x, int32_t y) {
    const uint8_t *rgba = nullptr;
    int32_t w = 0;
    vx_canvas_read_pixels(c, &rgba, &w, nullptr);
    return rgba + (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4U;
}

void test_fill_and_damage() {
    vx_canvas *c = make_canvas(16, 16);
    VX_CHECK_EQ(vx_canvas_clear(c, vx_color{0, 0, 0, 1}), VX_ERROR_INVALID_STATE); // no frame
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_OK);
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_ERROR_INVALID_STATE);
    VX_CHECK_EQ(vx_canvas_clear(c, vx_color{0, 0, 0, 1}), VX_OK);
    const vx_rect r{4, 4, 4, 4};
    VX_CHECK_EQ(vx_canvas_fill_rect(c, &r, vx_color{1, 0, 0, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    VX_CHECK_EQ(pixel(c, 5, 5)[0], 255); // red rect
    VX_CHECK_EQ(pixel(c, 3, 3)[0], 0);   // outside it

    // Damage-limited frame touches only the damaged area.
    const vx_irect dmg{0, 0, 1, 1};
    VX_CHECK_EQ(vx_canvas_begin_frame(c, &dmg), VX_OK);
    VX_CHECK_EQ(vx_canvas_clear(c, vx_color{0, 0, 1, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    VX_CHECK_EQ(pixel(c, 0, 0)[2], 255);
    VX_CHECK_EQ(pixel(c, 5, 5)[0], 255);

    vx_canvas_destroy(c);
}


int channel(const vx_canvas *c, int32_t x, int32_t y, int ch) { return pixel(c, x, y)[ch]; }

bool near(int value, int expected, int tolerance) { return std::abs(value - expected) <= tolerance; }

void test_backend_info() {
    vx_canvas *c = make_canvas(8, 8);
    VX_CHECK_EQ(vx_canvas_backend(c), static_cast<uint32_t>(VX_RENDER_BACKEND_SOFTWARE));
    const char *desc = vx_canvas_backend_description(c);
    VX_CHECK(desc != nullptr && std::strstr(desc, "software") != nullptr);
    VX_CHECK(!vx_canvas_supports_transparency(c)); // headless has nothing behind it
    VX_CHECK_EQ(vx_canvas_backend(nullptr), static_cast<uint32_t>(VX_RENDER_BACKEND_AUTO));
    vx_canvas_destroy(c);

    // Native backends refuse surfaces they cannot drive.
    vx_canvas_desc d{};
    d.struct_size = sizeof(d);
    d.surface.struct_size = sizeof(vx_surface_desc);
    d.surface.kind = VX_SURFACE_HEADLESS;
    d.surface.pixel_width = 8;
    d.surface.pixel_height = 8;
    d.surface.dpi_scale = 1.0f;
    vx_canvas *out = nullptr;
    d.backend = VX_RENDER_BACKEND_DIRECT2D;
    VX_CHECK_EQ(vx_canvas_create(&d, &out), VX_ERROR_UNSUPPORTED);
    d.backend = VX_RENDER_BACKEND_VULKAN;
    VX_CHECK_EQ(vx_canvas_create(&d, &out), VX_ERROR_UNSUPPORTED);
    d.backend = VX_RENDER_BACKEND_METAL;
    VX_CHECK_EQ(vx_canvas_create(&d, &out), VX_ERROR_UNSUPPORTED);
    VX_CHECK(out == nullptr);
    d.backend = VX_RENDER_BACKEND_SOFTWARE;
    d.surface.pixel_width = 0;
    VX_CHECK_EQ(vx_canvas_create(&d, &out), VX_ERROR_INVALID_ARGUMENT);
    d.surface.pixel_width = 8;
    d.surface.dpi_scale = 0.0f;
    VX_CHECK_EQ(vx_canvas_create(&d, &out), VX_ERROR_INVALID_ARGUMENT);
}

void test_rounded_rect() {
    vx_canvas *c = make_canvas(40, 40);
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_OK);
    VX_CHECK_EQ(vx_canvas_clear(c, vx_color{0, 0, 0, 1}), VX_OK);
    const vx_rect r{0, 0, 40, 40};
    const vx_corner_radii radii{10, 10, 10, 10};
    VX_CHECK_EQ(vx_canvas_fill_rounded_rect(c, &r, &radii, vx_color{1, 1, 1, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    VX_CHECK_EQ(channel(c, 0, 0, 0), 0);    // outside the corner arc
    VX_CHECK_EQ(channel(c, 20, 20, 0), 255); // centre
    VX_CHECK_EQ(channel(c, 20, 0, 0), 255);  // straight top edge
    VX_CHECK_EQ(channel(c, 10, 10, 0), 255); // inside arc centre
    VX_CHECK_EQ(channel(c, 1, 1, 0), 0);     // fully outside the arc
    const int edge = channel(c, 2, 2, 0);    // on the arc: anti-aliased
    VX_CHECK(edge > 0 && edge < 255);

    // Per-corner radii: only the top-left corner is rounded.
    const vx_corner_radii one{12, 0, 0, 0};
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_OK);
    VX_CHECK_EQ(vx_canvas_clear(c, vx_color{0, 0, 0, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_fill_rounded_rect(c, &r, &one, vx_color{1, 1, 1, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    VX_CHECK_EQ(channel(c, 0, 0, 0), 0);
    VX_CHECK_EQ(channel(c, 39, 0, 0), 255);
    VX_CHECK_EQ(channel(c, 39, 39, 0), 255);
    VX_CHECK_EQ(channel(c, 0, 39, 0), 255);

    // Oversized radii clamp to half the shorter side (a circle); a missing
    // radii pointer is rejected.
    const vx_corner_radii huge{500, 500, 500, 500};
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_OK);
    VX_CHECK_EQ(vx_canvas_clear(c, vx_color{0, 0, 0, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_fill_rounded_rect(c, &r, &huge, vx_color{1, 1, 1, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_fill_rounded_rect(c, &r, nullptr, vx_color{1, 1, 1, 1}),
                VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    VX_CHECK_EQ(channel(c, 20, 20, 0), 255);
    VX_CHECK_EQ(channel(c, 3, 3, 0), 0); // outside the circle
    VX_CHECK_EQ(channel(c, 20, 1, 0), 255);

    // Negative and non-finite radii clamp to 0 (square corner).
    const vx_corner_radii negative{-1, NAN, 0, 0};
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_OK);
    VX_CHECK_EQ(vx_canvas_clear(c, vx_color{0, 0, 0, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_fill_rounded_rect(c, &r, &negative, vx_color{1, 1, 1, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    VX_CHECK_EQ(channel(c, 0, 0, 0), 255);
    VX_CHECK_EQ(channel(c, 39, 0, 0), 255);
    vx_canvas_destroy(c);
}

void test_linear_gradient() {
    vx_canvas *c = make_canvas(101, 4);
    const vx_gradient_stop stops[2] = {{0.0f, vx_color{0, 0, 0, 1}}, {1.0f, vx_color{1, 1, 1, 1}}};
    const vx_rect r{0, 0, 101, 4};
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_OK);
    VX_CHECK_EQ(vx_canvas_fill_linear_gradient(c, &r, vx_point{0, 0}, vx_point{101, 0}, stops, 2),
                VX_OK);
    // Validation: too few stops, descending offsets, out of range.
    VX_CHECK_EQ(vx_canvas_fill_linear_gradient(c, &r, vx_point{0, 0}, vx_point{1, 0}, stops, 1),
                VX_ERROR_INVALID_ARGUMENT);
    const vx_gradient_stop backwards[2] = {{0.8f, vx_color{0, 0, 0, 1}},
                                           {0.2f, vx_color{1, 1, 1, 1}}};
    VX_CHECK_EQ(
        vx_canvas_fill_linear_gradient(c, &r, vx_point{0, 0}, vx_point{1, 0}, backwards, 2),
        VX_ERROR_INVALID_ARGUMENT);
    const vx_gradient_stop outside[2] = {{-0.5f, vx_color{0, 0, 0, 1}},
                                         {1.0f, vx_color{1, 1, 1, 1}}};
    VX_CHECK_EQ(vx_canvas_fill_linear_gradient(c, &r, vx_point{0, 0}, vx_point{1, 0}, outside, 2),
                VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    VX_CHECK(channel(c, 0, 1, 0) < 8);
    VX_CHECK(channel(c, 100, 1, 0) > 247);
    VX_CHECK(near(channel(c, 50, 1, 0), 128, 8));
    // Monotonic left to right.
    bool monotonic = true;
    for (int32_t x = 1; x < 101; ++x) {
        monotonic = monotonic && channel(c, x, 1, 0) >= channel(c, x - 1, 1, 0);
    }
    VX_CHECK(monotonic);
    vx_canvas_destroy(c);
}

void test_shadow() {
    vx_canvas *c = make_canvas(100, 100);
    const vx_rect box{30, 30, 40, 40};
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_OK);
    VX_CHECK_EQ(vx_canvas_clear(c, vx_color{1, 1, 1, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_draw_shadow(c, &box, 16.0f, vx_point{0, 0}, vx_color{0, 0, 0, 1}),
                VX_OK);
    VX_CHECK_EQ(vx_canvas_draw_shadow(c, &box, -1.0f, vx_point{0, 0}, vx_color{0, 0, 0, 1}),
                VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    // Gaussian falloff: dark inside, 50% at the edge, fading to white.
    VX_CHECK(channel(c, 50, 50, 0) < 10);
    VX_CHECK(near(channel(c, 30, 50, 0), 128, 12));
    VX_CHECK(channel(c, 22, 50, 0) > channel(c, 30, 50, 0));
    VX_CHECK(channel(c, 14, 50, 0) > channel(c, 22, 50, 0));
    VX_CHECK(channel(c, 2, 50, 0) > 250);
    // Symmetric.
    VX_CHECK(near(channel(c, 20, 50, 0), channel(c, 79, 50, 0), 2));
    VX_CHECK(near(channel(c, 50, 20, 0), channel(c, 50, 79, 0), 2));

    // Rounded shadow with offset: the shifted box centre is dark, the
    // original top-left corner is lighter than the rounded corner of a
    // square shadow would be.
    const vx_corner_radii radii{20, 20, 20, 20};
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_OK);
    VX_CHECK_EQ(vx_canvas_clear(c, vx_color{1, 1, 1, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_draw_rounded_shadow(c, &box, &radii, 4.0f, vx_point{10, 10},
                                              vx_color{0, 0, 0, 1}),
                VX_OK);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    VX_CHECK(channel(c, 60, 60, 0) < 10);
    VX_CHECK(channel(c, 41, 41, 0) > 200); // corner cut by the 20px radius
    VX_CHECK(channel(c, 60, 41, 0) < 100); // top edge, away from corners
    vx_canvas_destroy(c);
}

void test_clip_stack() {
    vx_canvas *c = make_canvas(20, 20);
    const vx_rect all{0, 0, 20, 20};
    const vx_rect left{0, 0, 10, 20};
    const vx_rect top{0, 0, 20, 10};
    VX_CHECK_EQ(vx_canvas_push_clip(c, &all), VX_ERROR_INVALID_STATE); // no frame
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_OK);
    VX_CHECK_EQ(vx_canvas_clear(c, vx_color{0, 0, 0, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_clip_depth(c), 0U);
    VX_CHECK_EQ(vx_canvas_pop_clip(c), VX_ERROR_INVALID_STATE); // nothing pushed
    VX_CHECK_EQ(vx_canvas_push_clip(c, &left), VX_OK);
    VX_CHECK_EQ(vx_canvas_push_clip(c, &top), VX_OK); // intersects: top-left quadrant
    VX_CHECK_EQ(vx_canvas_clip_depth(c), 2U);
    VX_CHECK_EQ(vx_canvas_fill_rect(c, &all, vx_color{1, 0, 0, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_pop_clip(c), VX_OK); // back to the left half
    VX_CHECK_EQ(vx_canvas_fill_rect(c, &all, vx_color{0, 1, 0, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_clip_depth(c), 1U);
    VX_CHECK_EQ(vx_canvas_push_clip(c, nullptr), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK); // pops the leftover clip
    VX_CHECK_EQ(vx_canvas_clip_depth(c), 0U);
    // Green filled the left half over the red quadrant; right half untouched.
    VX_CHECK_EQ(channel(c, 2, 2, 1), 255);
    VX_CHECK_EQ(channel(c, 2, 2, 0), 0);
    VX_CHECK_EQ(channel(c, 2, 15, 1), 255);
    VX_CHECK_EQ(channel(c, 15, 2, 1), 0);
    VX_CHECK_EQ(channel(c, 15, 15, 1), 0);

    // Nested clips that do not overlap clip everything.
    const vx_rect right{10, 0, 10, 20};
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_OK);
    VX_CHECK_EQ(vx_canvas_push_clip(c, &left), VX_OK);
    VX_CHECK_EQ(vx_canvas_push_clip(c, &right), VX_OK);
    VX_CHECK_EQ(vx_canvas_fill_rect(c, &all, vx_color{0, 0, 1, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    VX_CHECK_EQ(channel(c, 9, 5, 2), 0);
    VX_CHECK_EQ(channel(c, 10, 5, 2), 0);

    // Depth limit.
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_OK);
    for (uint32_t i = 0; i < VX_CANVAS_MAX_CLIP_DEPTH; ++i) {
        VX_CHECK_EQ(vx_canvas_push_clip(c, &all), VX_OK);
    }
    VX_CHECK_EQ(vx_canvas_push_clip(c, &all), VX_ERROR_LIMIT_REACHED);
    VX_CHECK_EQ(vx_canvas_clip_depth(c), static_cast<uint32_t>(VX_CANVAS_MAX_CLIP_DEPTH));
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    vx_canvas_destroy(c);
}

void test_damage_clips_drawing() {
    // The frame's damage is the base clip: nothing outside it changes.
    vx_canvas *c = make_canvas(20, 20);
    const vx_rect all{0, 0, 20, 20};
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_OK);
    VX_CHECK_EQ(vx_canvas_clear(c, vx_color{0, 0, 0, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    const vx_irect damage{5, 5, 4, 4};
    VX_CHECK_EQ(vx_canvas_begin_frame(c, &damage), VX_OK);
    VX_CHECK_EQ(vx_canvas_push_clip(c, &all), VX_OK); // cannot widen past damage
    const vx_corner_radii radii{2, 2, 2, 2};
    VX_CHECK_EQ(vx_canvas_fill_rounded_rect(c, &all, &radii, vx_color{1, 1, 1, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_draw_shadow(c, &all, 10.0f, vx_point{0, 0}, vx_color{1, 1, 1, 1}),
                VX_OK);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    VX_CHECK_EQ(channel(c, 6, 6, 0), 255);
    VX_CHECK_EQ(channel(c, 4, 6, 0), 0);
    VX_CHECK_EQ(channel(c, 9, 6, 0), 0);
    VX_CHECK_EQ(channel(c, 6, 9, 0), 0);
    vx_canvas_destroy(c);
}

void test_dpi_scale() {
    // Logical coordinates scale to physical pixels; clips snap to them.
    vx_canvas *c = make_canvas(30, 30, 1.5f);
    const vx_rect r{0, 0, 10, 10}; // 15x15 physical
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_OK);
    VX_CHECK_EQ(vx_canvas_clear(c, vx_color{0, 0, 0, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_fill_rect(c, &r, vx_color{1, 0, 0, 1}), VX_OK);
    const vx_rect clip{10, 10, 10, 10}; // physical 15..30
    VX_CHECK_EQ(vx_canvas_push_clip(c, &clip), VX_OK);
    const vx_rect all{0, 0, 20, 20};
    VX_CHECK_EQ(vx_canvas_fill_rect(c, &all, vx_color{0, 0, 1, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    VX_CHECK_EQ(channel(c, 14, 14, 0), 255);
    VX_CHECK_EQ(channel(c, 15, 15, 0), 0);
    VX_CHECK_EQ(channel(c, 15, 15, 2), 255);
    VX_CHECK_EQ(channel(c, 29, 29, 2), 255);
    VX_CHECK_EQ(channel(c, 14, 20, 2), 0);

    // Resize keeps working and changes the readback size.
    vx_surface_desc s{};
    s.struct_size = sizeof(s);
    s.kind = VX_SURFACE_HEADLESS;
    s.pixel_width = 40;
    s.pixel_height = 20;
    s.dpi_scale = 2.0f;
    VX_CHECK_EQ(vx_canvas_resize(c, &s), VX_OK);
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_OK);
    VX_CHECK_EQ(vx_canvas_resize(c, &s), VX_ERROR_INVALID_STATE); // not mid-frame
    VX_CHECK_EQ(vx_canvas_clear(c, vx_color{0, 1, 0, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    const uint8_t *rgba = nullptr;
    int32_t w = 0;
    int32_t h = 0;
    VX_CHECK_EQ(vx_canvas_read_pixels(c, &rgba, &w, &h), VX_OK);
    VX_CHECK_EQ(w, 40);
    VX_CHECK_EQ(h, 20);
    VX_CHECK_EQ(channel(c, 39, 19, 1), 255);
    vx_canvas_destroy(c);
}

struct PassLog {
    std::vector<int> order;
    int destroyed = 0;
};

vx_result pass_a(void *ud, vx_canvas *, const vx_irect *) {
    static_cast<PassLog *>(ud)->order.push_back(1);
    return VX_OK;
}
vx_result pass_b(void *ud, vx_canvas *, const vx_irect *) {
    static_cast<PassLog *>(ud)->order.push_back(2);
    return VX_OK;
}
void pass_destroy(void *ud) { ++static_cast<PassLog *>(ud)->destroyed; }

void test_image_quads() {
    vx_canvas *c = make_canvas(32, 16);
    // 4x4 A8 image: left half opaque, right half 50%.
    uint8_t a8[4 * 8] = {};
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            a8[y * 8 + x] = x < 2 ? 255 : 128;
        }
    }
    vx_image_view img{};
    img.struct_size = sizeof(img);
    img.format = VX_PIXEL_A8;
    img.width = 4;
    img.height = 4;
    img.stride = 8;
    img.pixels = a8;
    img.id = 7;
    img.version = 1;
    const vx_image_quad q{2, 3, 0, 0, 4, 4};
    VX_CHECK_EQ(vx_canvas_draw_image_quads(c, &img, &q, 1, vx_color{1, 0, 0, 1}),
                VX_ERROR_INVALID_STATE); // no frame
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_OK);
    VX_CHECK_EQ(vx_canvas_clear(c, vx_color{0, 0, 0, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_draw_image_quads(c, &img, &q, 1, vx_color{1, 0, 0, 1}), VX_OK);

    // Validation: out-of-image source, bad stride, zero id.
    vx_image_quad bad = q;
    bad.src_x = 1;
    VX_CHECK_EQ(vx_canvas_draw_image_quads(c, &img, &bad, 1, vx_color{1, 0, 0, 1}),
                VX_ERROR_INVALID_ARGUMENT);
    vx_image_view bad_img = img;
    bad_img.stride = 3;
    VX_CHECK_EQ(vx_canvas_draw_image_quads(c, &bad_img, &q, 1, vx_color{1, 0, 0, 1}),
                VX_ERROR_INVALID_ARGUMENT);
    bad_img = img;
    bad_img.id = 0;
    VX_CHECK_EQ(vx_canvas_draw_image_quads(c, &bad_img, &q, 1, vx_color{1, 0, 0, 1}),
                VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_canvas_draw_image_quads(c, &img, nullptr, 0, vx_color{1, 0, 0, 1}), VX_OK);

    // LCD: red-channel-only coverage turns only the red channel on (opaque target).
    uint8_t lcd[2 * 4] = {255, 0, 0, 255, 255, 0, 0, 255};
    vx_image_view limg = img;
    limg.format = VX_PIXEL_LCD_RGBA;
    limg.width = 2;
    limg.height = 1;
    limg.stride = 8;
    limg.pixels = lcd;
    limg.id = 8;
    const vx_image_quad lq{20, 2, 0, 0, 2, 1};
    VX_CHECK_EQ(vx_canvas_draw_image_quads(c, &limg, &lq, 1, vx_color{1, 1, 1, 1}), VX_OK);

    // RGBA premultiplied: a green block, at half alpha via color.a.
    uint8_t rgba[4] = {0, 255, 0, 255};
    vx_image_view cimg = img;
    cimg.format = VX_PIXEL_RGBA8_PREMUL;
    cimg.width = 1;
    cimg.height = 1;
    cimg.stride = 4;
    cimg.pixels = rgba;
    cimg.id = 9;
    const vx_image_quad cq{25, 2, 0, 0, 1, 1};
    VX_CHECK_EQ(vx_canvas_draw_image_quads(c, &cimg, &cq, 1, vx_color{1, 1, 1, 0.5f}), VX_OK);

    // Clipped: nothing lands outside the clip.
    const vx_rect clip{0, 10, 32, 6};
    VX_CHECK_EQ(vx_canvas_push_clip(c, &clip), VX_OK);
    const vx_image_quad clipped{10, 8, 0, 0, 4, 4};
    VX_CHECK_EQ(vx_canvas_draw_image_quads(c, &img, &clipped, 1, vx_color{0, 0, 1, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_draw_image_quads(c, &limg, &lq, 0, vx_color{0, 0, 1, 1}), VX_OK);
    const vx_image_quad lclip{20, 9, 0, 0, 2, 1};
    VX_CHECK_EQ(vx_canvas_draw_image_quads(c, &limg, &lclip, 1, vx_color{1, 1, 1, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_pop_clip(c), VX_OK);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);

    VX_CHECK_EQ(pixel(c, 2, 3)[0], 255);                // opaque coverage
    VX_CHECK(std::abs(pixel(c, 5, 3)[0] - 128) <= 2);   // half coverage
    VX_CHECK_EQ(pixel(c, 6, 3)[0], 0);                  // right of the quad
    VX_CHECK_EQ(pixel(c, 2, 7)[0], 0);                  // below the quad
    VX_CHECK_EQ(pixel(c, 20, 2)[0], 255);               // LCD red channel
    VX_CHECK_EQ(pixel(c, 20, 2)[1], 0);
    VX_CHECK_EQ(pixel(c, 20, 2)[2], 0);
    VX_CHECK(std::abs(pixel(c, 25, 2)[1] - 128) <= 2);  // emoji at half alpha
    VX_CHECK_EQ(pixel(c, 10, 9)[2], 0);                 // clipped away (y < 10)
    VX_CHECK_EQ(pixel(c, 10, 10)[2], 255);              // inside the clip
    VX_CHECK_EQ(pixel(c, 20, 9)[0], 0);                 // LCD path clips too
    vx_canvas_destroy(c);
}

void test_render_pass_hook() {
    PassLog log;
    vx_render_pass_vtable vt{};
    vt.struct_size = sizeof(vt);
    vt.abi_version = VX_API_VERSION;
    vt.name = "test.second";
    vt.order = 10;
    vt.userdata = &log;
    vt.execute = pass_b;
    vt.destroy = pass_destroy;
    vx_render_pass_id id_b = 0;
    VX_CHECK_EQ(vx_register_render_pass(&vt, &id_b), VX_OK);
    VX_CHECK_EQ(vx_register_render_pass(&vt, nullptr), VX_ERROR_ALREADY_EXISTS);

    vt.name = "test.first";
    vt.order = -5;
    vt.execute = pass_a;
    vx_render_pass_id id_a = 0;
    VX_CHECK_EQ(vx_register_render_pass(&vt, &id_a), VX_OK);
    VX_CHECK_EQ(vx_render_pass_count(), 2U);

    vx_render_pass_vtable bad = vt;
    bad.name = "test.bad";
    bad.abi_version = VX_MAKE_VERSION(VX_API_VERSION_MAJOR_VALUE + 1, 0, 0);
    VX_CHECK_EQ(vx_register_render_pass(&bad, nullptr), VX_ERROR_ABI_MISMATCH);
    bad.abi_version = VX_API_VERSION;
    bad.execute = nullptr;
    VX_CHECK_EQ(vx_register_render_pass(&bad, nullptr), VX_ERROR_INVALID_ARGUMENT);

    vx_canvas *c = make_canvas(4, 4);
    vx_canvas_begin_frame(c, nullptr);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    VX_CHECK(log.order == (std::vector<int>{1, 2}));
    vx_canvas_destroy(c);

    VX_CHECK_EQ(vx_unregister_render_pass(id_a), VX_OK);
    VX_CHECK_EQ(vx_unregister_render_pass(id_b), VX_OK);
    VX_CHECK_EQ(vx_unregister_render_pass(id_b), VX_ERROR_NOT_FOUND);
    VX_CHECK_EQ(log.destroyed, 2);
    VX_CHECK_EQ(vx_render_pass_count(), 0U);
}

} // namespace

// The fast paths (uniform radii: plain middle rows plus two corner caps;
// large shadows: a solid middle plus four mask bands) must draw what the
// general paths draw, at fractional positions and a fractional scale.
int max_diff(const vx_canvas *a, const vx_canvas *b, int32_t w, int32_t h) {
    const uint8_t *pa = nullptr;
    const uint8_t *pb = nullptr;
    int32_t wa = 0;
    int32_t wb = 0;
    vx_canvas_read_pixels(a, &pa, &wa, nullptr);
    vx_canvas_read_pixels(b, &pb, &wb, nullptr);
    int worst = 0;
    for (int32_t y = 0; y < h; ++y) {
        for (int32_t x = 0; x < w; ++x) {
            const size_t ia = (static_cast<size_t>(y) * static_cast<size_t>(wa) + static_cast<size_t>(x)) * 4U;
            const size_t ib = (static_cast<size_t>(y) * static_cast<size_t>(wb) + static_cast<size_t>(x)) * 4U;
            for (size_t ch = 0; ch < 4; ++ch) {
                worst = std::max(worst, std::abs(int(pa[ia + ch]) - int(pb[ib + ch])));
            }
        }
    }
    return worst;
}

void test_fast_paths_match() {
    const int32_t w = 240;
    const int32_t h = 240;
    for (const float alpha : {1.0f, 0.55f}) {
        for (const float off : {0.0f, 0.3f, 0.5f, 0.77f}) {
            vx_canvas *a = make_canvas(w, h, 1.5f);
            vx_canvas *b = make_canvas(w, h, 1.5f);
            const vx_rect r{10.0f + off, 12.0f + off * 0.5f, 120.5f + off, 130.25f - off};
            const vx_corner_radii uniform{9.0f, 9.0f, 9.0f, 9.0f};
            const vx_corner_radii general{9.0f, 9.0f, 9.0f, 9.0001f}; // takes the path rasterizer
            for (vx_canvas *c : {a, b}) {
                vx_canvas_begin_frame(c, nullptr);
                vx_canvas_clear(c, vx_color{1, 1, 1, 1});
                vx_canvas_fill_rounded_rect(c, &r, c == a ? &uniform : &general, vx_color{0.1f, 0.4f, 0.8f, alpha});
                vx_canvas_end_frame(c);
            }
            VX_CHECK(max_diff(a, b, w, h) <= 2);
            vx_canvas_destroy(a);
            vx_canvas_destroy(b);
        }
    }
    // A large shadow (its steepest edge step is 8): no seam between the solid middle and the bands, the
    // middle at the full shadow color, and the same pixels under a clip.
    vx_canvas *c = make_canvas(w, h, 1.5f);
    vx_canvas *clipped = make_canvas(w, h, 1.5f);
    const vx_rect r{20.3f, 18.6f, 110.0f, 120.0f};
    const vx_corner_radii radii{8.0f, 8.0f, 8.0f, 8.0f};
    const vx_color sc{0.0f, 0.0f, 0.0f, 0.5f};
    vx_canvas_begin_frame(c, nullptr);
    vx_canvas_clear(c, vx_color{1, 1, 1, 1});
    vx_canvas_draw_rounded_shadow(c, &r, &radii, 8.0f, vx_point{0.0f, 2.0f}, sc);
    vx_canvas_end_frame(c);
    const int32_t mid_y = static_cast<int32_t>((r.y + 2.0f + r.height * 0.5f) * 1.5f);
    const int32_t mid_x = static_cast<int32_t>((r.x + r.width * 0.5f) * 1.5f);
    VX_CHECK(std::abs(channel(c, mid_x, mid_y, 0) - 128) <= 1);
    for (int32_t x = 1; x < w; ++x) {
        VX_CHECK(std::abs(channel(c, x, mid_y, 0) - channel(c, x - 1, mid_y, 0)) <= 10);
    }
    for (int32_t y = 1; y < h; ++y) {
        VX_CHECK(std::abs(channel(c, mid_x, y, 0) - channel(c, mid_x, y - 1, 0)) <= 10);
    }
    vx_canvas_begin_frame(clipped, nullptr);
    vx_canvas_clear(clipped, vx_color{1, 1, 1, 1});
    const vx_rect clip{40.0f, 30.0f, 70.0f, 60.0f};
    vx_canvas_push_clip(clipped, &clip);
    vx_canvas_draw_rounded_shadow(clipped, &r, &radii, 8.0f, vx_point{0.0f, 2.0f}, sc);
    vx_canvas_pop_clip(clipped);
    vx_canvas_end_frame(clipped);
    {
        const uint8_t *pa = nullptr;
        const uint8_t *pb = nullptr;
        int32_t wa = 0;
        int32_t wb = 0;
        vx_canvas_read_pixels(c, &pa, &wa, nullptr);
        vx_canvas_read_pixels(clipped, &pb, &wb, nullptr);
        bool same = true;
        for (int32_t y = 46; y < 134; ++y) {
            for (int32_t x = 61; x < 164; ++x) {
                same = same && pa[(static_cast<size_t>(y) * static_cast<size_t>(wa) + static_cast<size_t>(x)) * 4U] ==
                                   pb[(static_cast<size_t>(y) * static_cast<size_t>(wb) + static_cast<size_t>(x)) * 4U];
            }
        }
        VX_CHECK(same);
    }
    VX_CHECK_EQ(channel(clipped, 50, 100, 0), 255); // left of the clip: untouched
    vx_canvas_destroy(c);
    vx_canvas_destroy(clipped);

    // An opaque clear stays inside the clip, and an opaque fill at
    // fractional edges matches the general rasterizer.
    vx_canvas *k = make_canvas(w, h, 1.5f);
    vx_canvas_begin_frame(k, nullptr);
    vx_canvas_clear(k, vx_color{1, 1, 1, 1});
    const vx_rect kc{20.0f, 20.0f, 60.0f, 40.0f};
    vx_canvas_push_clip(k, &kc);
    vx_canvas_clear(k, vx_color{1, 0, 0, 1});
    vx_canvas_pop_clip(k);
    vx_canvas_end_frame(k);
    VX_CHECK_EQ(channel(k, 60, 60, 1), 0);   // inside: red
    VX_CHECK_EQ(channel(k, 60, 60, 0), 255);
    VX_CHECK_EQ(channel(k, 29, 60, 1), 255); // left of the clip: still white
    VX_CHECK_EQ(channel(k, 60, 91, 1), 255); // below it
    vx_canvas_destroy(k);
}

int main() {
    test_image_quads();
    test_fill_and_damage();
    test_backend_info();
    test_rounded_rect();
    test_linear_gradient();
    test_shadow();
    test_fast_paths_match();
    test_clip_stack();
    test_damage_clips_drawing();
    test_dpi_scale();
    test_render_pass_hook();
    VX_TEST_MAIN_END();
}
