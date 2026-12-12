// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Links ONLY vexel-render (+ vexel-base): software canvas, clipping, damage
// and the vx_register_render_pass plugin hook.

#include "vx_test.hpp"

#include <vexel/vexel.h>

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

void test_fill_and_clip() {
    vx_canvas *c = make_canvas(16, 16);
    VX_CHECK_EQ(vx_canvas_clear(c, vx_color{0, 0, 0, 1}), VX_ERROR_INVALID_STATE); // no frame
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_OK);
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_ERROR_INVALID_STATE);
    VX_CHECK_EQ(vx_canvas_clear(c, vx_color{0, 0, 0, 1}), VX_OK);
    const vx_rect r{4, 4, 4, 4};
    VX_CHECK_EQ(vx_canvas_fill_rect(c, &r, vx_color{1, 0, 0, 1}), VX_OK);
    const vx_rect clip{0, 0, 2, 2};
    VX_CHECK_EQ(vx_canvas_push_clip(c, &clip), VX_OK);
    const vx_rect all{0, 0, 16, 16};
    VX_CHECK_EQ(vx_canvas_fill_rect(c, &all, vx_color{0, 1, 0, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_pop_clip(c), VX_OK);
    VX_CHECK_EQ(vx_canvas_pop_clip(c), VX_ERROR_INVALID_STATE);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);

    VX_CHECK_EQ(pixel(c, 5, 5)[0], 255); // red rect
    VX_CHECK_EQ(pixel(c, 5, 5)[1], 0);
    VX_CHECK_EQ(pixel(c, 1, 1)[1], 255); // green inside clip
    VX_CHECK_EQ(pixel(c, 3, 3)[1], 0);   // outside clip untouched

    // Damage-limited frame touches only the damaged area.
    const vx_irect dmg{0, 0, 1, 1};
    VX_CHECK_EQ(vx_canvas_begin_frame(c, &dmg), VX_OK);
    VX_CHECK_EQ(vx_canvas_clear(c, vx_color{0, 0, 1, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    VX_CHECK_EQ(pixel(c, 0, 0)[2], 255);
    VX_CHECK_EQ(pixel(c, 5, 5)[0], 255);

    // Rounded rect leaves the corner pixel empty.
    VX_CHECK_EQ(vx_canvas_begin_frame(c, nullptr), VX_OK);
    vx_canvas_clear(c, vx_color{0, 0, 0, 0});
    const vx_corner_radii radii{6, 6, 6, 6};
    VX_CHECK_EQ(vx_canvas_fill_rounded_rect(c, &all, &radii, vx_color{1, 1, 1, 1}), VX_OK);
    VX_CHECK_EQ(vx_canvas_end_frame(c), VX_OK);
    VX_CHECK_EQ(pixel(c, 0, 0)[3], 0);
    VX_CHECK_EQ(pixel(c, 8, 8)[3], 255);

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

int main() {
    test_fill_and_clip();
    test_render_pass_hook();
    VX_TEST_MAIN_END();
}
