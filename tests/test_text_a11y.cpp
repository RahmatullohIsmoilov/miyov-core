// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Links ONLY vexel-text and vexel-a11y (+ vexel-base).

#include "vx_test.hpp"

#include <vexel/a11y.h>
#include <vexel/text.h>

#include <cstring>

namespace {

void test_text() {
    vx_text_context *ctx = nullptr;
    VX_CHECK_EQ(vx_text_context_create(&ctx), VX_OK);
    const unsigned char blob[4] = {0, 1, 0, 0};
    VX_CHECK_EQ(vx_font_register_memory(ctx, "Inter", blob, sizeof(blob)), VX_OK);
    VX_CHECK_EQ(vx_font_register_memory(ctx, "Inter", blob, sizeof(blob)),
                VX_ERROR_ALREADY_EXISTS);
    VX_CHECK_EQ(vx_text_set_antialias(ctx, VX_TEXT_AA_SUBPIXEL), VX_OK);
    VX_CHECK_EQ(vx_text_set_antialias(ctx, 99U), VX_ERROR_INVALID_ARGUMENT);

    vx_font_desc fd{};
    fd.struct_size = sizeof(fd);
    fd.family = "Inter";
    fd.size = 13.0f;
    fd.weight = VX_FONT_WEIGHT_REGULAR;
    vx_font *font = nullptr;
    VX_CHECK_EQ(vx_font_create(ctx, &fd, &font), VX_ERROR_NOT_IMPLEMENTED); // Phase 2
    VX_CHECK(font == nullptr);
    vx_font_destroy(nullptr);
    vx_text_context_destroy(ctx);
}

void test_a11y() {
    vx_a11y_tree *tree = nullptr;
    VX_CHECK_EQ(vx_a11y_tree_create(&tree), VX_OK);
    vx_a11y_node *root = vx_a11y_tree_root(tree);
    VX_CHECK_EQ(vx_a11y_node_get_role(root), static_cast<uint32_t>(VX_A11Y_ROLE_WINDOW));

    vx_a11y_node *button = nullptr;
    VX_CHECK_EQ(vx_a11y_node_add_child(root, VX_A11Y_ROLE_BUTTON, &button), VX_OK);
    VX_CHECK_EQ(vx_a11y_node_set_label(button, "Save changes"), VX_OK);
    VX_CHECK_EQ(vx_a11y_node_set_state(button, VX_A11Y_STATE_FOCUSABLE), VX_OK);

    char buf[5];
    VX_CHECK_EQ(vx_a11y_node_get_label(button, buf, sizeof(buf)), 12U);
    VX_CHECK(std::strcmp(buf, "Save") == 0); // truncated, NUL-terminated
    VX_CHECK(vx_a11y_node_get_id(button) != vx_a11y_node_get_id(root));
    VX_CHECK_EQ(vx_a11y_tree_node_count(tree), 2U);

    VX_CHECK_EQ(vx_a11y_node_add_action(button, VX_A11Y_ACTION_CLICK), VX_OK);
    VX_CHECK(vx_a11y_node_supports_action(button, VX_A11Y_ACTION_CLICK));
    VX_CHECK(!vx_a11y_node_supports_action(button, VX_A11Y_ACTION_INCREMENT));
    VX_CHECK_EQ(vx_a11y_node_add_action(button, 99U), VX_ERROR_INVALID_ARGUMENT);

    VX_CHECK_EQ(vx_a11y_tree_set_focus(tree, vx_a11y_node_get_id(button)), VX_OK);
    VX_CHECK_EQ(vx_a11y_tree_get_focus(tree), vx_a11y_node_get_id(button));
    VX_CHECK_EQ(vx_a11y_tree_set_focus(tree, 12345U), VX_ERROR_NOT_FOUND);
    VX_CHECK_EQ(vx_a11y_tree_set_focus(tree, 0U), VX_OK);

    VX_CHECK_EQ(vx_a11y_tree_set_action_handler(tree, nullptr, nullptr), VX_OK);
    vx_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    VX_CHECK_EQ(vx_a11y_tree_attach(tree, &surface), VX_ERROR_NOT_IMPLEMENTED); // Phase 2
    VX_CHECK_EQ(vx_a11y_tree_publish(tree), VX_ERROR_NOT_IMPLEMENTED);         // Phase 2
    vx_a11y_tree_destroy(tree);
}

} // namespace

int main() {
    test_text();
    test_a11y();
    VX_TEST_MAIN_END();
}
