// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Links ONLY vexel-layout (+ vexel-base): no window, no renderer.

#include "vx_test.hpp"

#include <vexel/layout.h>

#include <cmath>

namespace {

bool near(float a, float b) { return std::fabs(a - b) < 0.01f; }

vx_layout_node *fixed(float w, float h) {
    vx_layout_node *n = nullptr;
    vx_layout_node_create(&n);
    vx_layout_style s;
    vx_layout_style_init(&s);
    s.width = vx_dimension{w, VX_UNIT_POINTS};
    s.height = vx_dimension{h, VX_UNIT_POINTS};
    vx_layout_node_set_style(n, &s);
    return n;
}

vx_size measure_text(vx_layout_node *, vx_size, void *) { return vx_size{42.0f, 12.0f}; }

void test_row_with_grow() {
    vx_layout_node *root = nullptr;
    VX_CHECK_EQ(vx_layout_node_create(&root), VX_OK);
    vx_layout_style s;
    vx_layout_style_init(&s);
    s.padding = vx_edges{10, 10, 10, 10};
    s.gap = 5;
    VX_CHECK_EQ(vx_layout_node_set_style(root, &s), VX_OK);

    vx_layout_node *a = fixed(50, 20);
    vx_layout_node *b = fixed(30, 20);
    vx_layout_style bs;
    vx_layout_node_get_style(b, &bs);
    bs.flex_grow = 1.0f;
    vx_layout_node_set_style(b, &bs);
    vx_layout_node *leaf = nullptr;
    vx_layout_node_create(&leaf);
    vx_layout_node_set_measure(leaf, measure_text, nullptr);

    VX_CHECK_EQ(vx_layout_node_append_child(root, a), VX_OK);
    VX_CHECK_EQ(vx_layout_node_append_child(root, b), VX_OK);
    VX_CHECK_EQ(vx_layout_node_append_child(root, leaf), VX_OK);
    VX_CHECK_EQ(vx_layout_node_append_child(root, a), VX_ERROR_INVALID_STATE);
    VX_CHECK_EQ(vx_layout_node_append_child(a, root), VX_ERROR_INVALID_ARGUMENT); // cycle
    VX_CHECK(vx_layout_node_is_dirty(root));

    VX_CHECK_EQ(vx_layout_compute(root, vx_size{300, 100}), VX_OK);
    VX_CHECK(!vx_layout_node_is_dirty(root));

    vx_rect f{};
    vx_layout_node_get_frame(root, &f);
    VX_CHECK(near(f.width, 300) && near(f.height, 100));
    vx_layout_node_get_frame(a, &f);
    VX_CHECK(near(f.x, 10) && near(f.y, 10) && near(f.width, 50) && near(f.height, 20));
    // inner width 280; used = 50 + 30 + 42 + 2*5 = 132; b grows by 148 -> 178.
    vx_layout_node_get_frame(b, &f);
    VX_CHECK(near(f.x, 65) && near(f.width, 178));
    vx_layout_node_get_frame(leaf, &f);
    VX_CHECK(near(f.x, 248) && near(f.width, 42));
    VX_CHECK(near(f.height, 80)); // stretched on cross axis

    VX_CHECK_EQ(vx_layout_node_remove_child(root, leaf), VX_OK);
    VX_CHECK_EQ(vx_layout_node_child_count(root), 2U);
    vx_layout_node_destroy(leaf); // caller owns it again
    vx_layout_node_destroy(root); // frees a and b too
}

void test_column_center() {
    vx_layout_node *root = nullptr;
    vx_layout_node_create(&root);
    vx_layout_style s;
    vx_layout_style_init(&s);
    s.direction = VX_FLEX_COLUMN;
    s.justify_content = VX_ALIGN_CENTER;
    s.align_items = VX_ALIGN_CENTER;
    vx_layout_node_set_style(root, &s);
    vx_layout_node *c = fixed(20, 10);
    vx_layout_node_append_child(root, c);
    VX_CHECK_EQ(vx_layout_compute(root, vx_size{100, 50}), VX_OK);
    vx_rect f{};
    vx_layout_node_get_frame(c, &f);
    VX_CHECK(near(f.x, 40) && near(f.y, 20));

    s.display = VX_DISPLAY_GRID;
    VX_CHECK_EQ(vx_layout_node_set_style(root, &s), VX_ERROR_NOT_IMPLEMENTED);
    VX_CHECK_EQ(vx_layout_compute(root, vx_size{-1, 0}), VX_ERROR_INVALID_ARGUMENT);
    vx_layout_node_destroy(c); // destroying an attached child detaches it
    VX_CHECK_EQ(vx_layout_node_child_count(root), 0U);
    vx_layout_node_destroy(root);
}

} // namespace

int main() {
    test_row_with_grow();
    test_column_center();
    VX_TEST_MAIN_END();
}
