// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Links ONLY vexel-layout (+ vexel-base): no window, no renderer. Phase 0
// covers the node tree; solver tests arrive with the Phase 2 solver.

#include "vx_test.hpp"

#include <vexel/layout.h>

namespace {

void test_tree_ownership() {
    vx_layout_node *root = nullptr;
    VX_CHECK_EQ(vx_layout_node_create(&root), VX_OK);
    vx_layout_node *a = nullptr;
    vx_layout_node *b = nullptr;
    vx_layout_node_create(&a);
    vx_layout_node_create(&b);

    VX_CHECK_EQ(vx_layout_node_append_child(root, a), VX_OK);
    VX_CHECK_EQ(vx_layout_node_append_child(root, b), VX_OK);
    VX_CHECK_EQ(vx_layout_node_append_child(root, a), VX_ERROR_INVALID_STATE);
    VX_CHECK_EQ(vx_layout_node_append_child(a, root), VX_ERROR_INVALID_ARGUMENT); // cycle
    VX_CHECK_EQ(vx_layout_node_child_count(root), 2U);
    VX_CHECK(vx_layout_node_child_at(root, 1) == b);
    VX_CHECK(vx_layout_node_child_at(root, 2) == nullptr);

    VX_CHECK_EQ(vx_layout_node_remove_child(root, b), VX_OK);
    VX_CHECK_EQ(vx_layout_node_remove_child(root, b), VX_ERROR_NOT_FOUND);
    vx_layout_node_destroy(b); // caller owns it again
    vx_layout_node_destroy(a); // destroying an attached child detaches it
    VX_CHECK_EQ(vx_layout_node_child_count(root), 0U);
    vx_layout_node_destroy(root);
}

void test_style_and_dirty() {
    vx_layout_node *root = nullptr;
    vx_layout_node *child = nullptr;
    vx_layout_node_create(&root);
    vx_layout_node_create(&child);
    vx_layout_node_append_child(root, child);

    vx_layout_style s;
    vx_layout_style_init(&s);
    VX_CHECK_EQ(s.struct_size, static_cast<uint32_t>(sizeof(vx_layout_style)));
    VX_CHECK_EQ(s.direction, static_cast<uint32_t>(VX_FLEX_ROW));
    s.direction = VX_FLEX_COLUMN;
    s.gap = 4.0f;
    VX_CHECK_EQ(vx_layout_node_set_style(child, &s), VX_OK);
    vx_layout_style out;
    VX_CHECK_EQ(vx_layout_node_get_style(child, &out), VX_OK);
    VX_CHECK_EQ(out.direction, static_cast<uint32_t>(VX_FLEX_COLUMN));
    VX_CHECK(vx_layout_node_is_dirty(root)); // dirtiness propagates up

    s.struct_size = 4; // foreign/older ABI
    VX_CHECK_EQ(vx_layout_node_set_style(child, &s), VX_ERROR_INVALID_ARGUMENT);

    VX_CHECK_EQ(vx_layout_compute(root, vx_size{100, 50}), VX_ERROR_NOT_IMPLEMENTED);
    VX_CHECK_EQ(vx_layout_compute(root, vx_size{-1, 0}), VX_ERROR_INVALID_ARGUMENT);
    vx_layout_node_destroy(root);
}

} // namespace

int main() {
    test_tree_ownership();
    test_style_and_dirty();
    VX_TEST_MAIN_END();
}
