// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Links ONLY vexel-a11y (+ vexel-base): no window, no renderer.

#include "vx_test.hpp"

#include <vexel/a11y.h>

#include <cstring>
#include <limits>

namespace {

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
    surface.kind = VX_SURFACE_HEADLESS;
    VX_CHECK_EQ(vx_a11y_tree_attach(tree, &surface), VX_ERROR_UNSUPPORTED); // no OS window
    VX_CHECK(!vx_a11y_tree_is_active(tree));
    VX_CHECK_EQ(vx_a11y_tree_publish(tree), VX_OK); // not attached: nothing to send
    VX_CHECK_EQ(vx_a11y_tree_pending_count(tree), 0U);
    vx_a11y_tree_destroy(tree);
}

// Every change marks exactly the nodes an incremental AccessKit update needs.
void test_dirty_tracking() {
    vx_a11y_tree *tree = nullptr;
    VX_CHECK_EQ(vx_a11y_tree_create(&tree), VX_OK);
    vx_a11y_node *root = vx_a11y_tree_root(tree);
    VX_CHECK_EQ(vx_a11y_tree_pending_count(tree), 0U);

    vx_a11y_node *list = nullptr;
    VX_CHECK_EQ(vx_a11y_node_add_child(root, VX_A11Y_ROLE_LIST, &list), VX_OK);
    VX_CHECK_EQ(vx_a11y_tree_pending_count(tree), 2U); // the new node and its parent
    VX_CHECK_EQ(vx_a11y_tree_publish(tree), VX_OK);
    VX_CHECK_EQ(vx_a11y_tree_pending_count(tree), 0U);

    // Same value again: no change, nothing queued.
    VX_CHECK_EQ(vx_a11y_node_set_label(list, ""), VX_OK);
    const vx_rect zero{0.0f, 0.0f, 0.0f, 0.0f};
    VX_CHECK_EQ(vx_a11y_node_set_bounds(list, &zero), VX_OK);
    VX_CHECK_EQ(vx_a11y_node_set_state(list, 0U), VX_OK);
    VX_CHECK_EQ(vx_a11y_tree_pending_count(tree), 0U);

    // Several changes to one node queue it once.
    VX_CHECK_EQ(vx_a11y_node_set_label(list, "Files"), VX_OK);
    VX_CHECK_EQ(vx_a11y_node_set_value(list, "3 items"), VX_OK);
    VX_CHECK_EQ(vx_a11y_node_set_description(list, "Recently opened"), VX_OK);
    const vx_rect r{10.0f, 20.0f, 200.0f, 300.0f};
    VX_CHECK_EQ(vx_a11y_node_set_bounds(list, &r), VX_OK);
    VX_CHECK_EQ(vx_a11y_tree_pending_count(tree), 1U);
    VX_CHECK_EQ(vx_a11y_tree_publish(tree), VX_OK);

    // A scale change re-sends the root (it carries the DPI transform).
    VX_CHECK_EQ(vx_a11y_tree_set_scale(tree, 1.5f), VX_OK);
    VX_CHECK_EQ(vx_a11y_tree_pending_count(tree), 1U);
    VX_CHECK_EQ(vx_a11y_tree_set_scale(tree, 0.0f), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_a11y_tree_publish(tree), VX_OK);

    // Remove a subtree: nodes go away, the parent is queued, focus inside
    // the subtree falls back to the root (reported as 0).
    vx_a11y_node *items[3] = {};
    for (auto &item : items) {
        VX_CHECK_EQ(vx_a11y_node_add_child(list, VX_A11Y_ROLE_LIST_ITEM, &item), VX_OK);
    }
    vx_a11y_node *nested = nullptr;
    VX_CHECK_EQ(vx_a11y_node_add_child(items[1], VX_A11Y_ROLE_BUTTON, &nested), VX_OK);
    VX_CHECK_EQ(vx_a11y_tree_node_count(tree), 6U);
    VX_CHECK_EQ(vx_a11y_tree_set_focus(tree, vx_a11y_node_get_id(nested)), VX_OK);
    VX_CHECK_EQ(vx_a11y_tree_publish(tree), VX_OK);
    const vx_a11y_node_id removed_id = vx_a11y_node_get_id(items[1]);
    VX_CHECK_EQ(vx_a11y_node_remove(items[1]), VX_OK);
    VX_CHECK_EQ(vx_a11y_tree_node_count(tree), 4U);
    VX_CHECK_EQ(vx_a11y_tree_pending_count(tree), 1U); // the list
    VX_CHECK_EQ(vx_a11y_tree_get_focus(tree), 0U);
    VX_CHECK_EQ(vx_a11y_tree_set_focus(tree, removed_id), VX_ERROR_NOT_FOUND);
    VX_CHECK_EQ(vx_a11y_node_remove(root), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_a11y_node_remove(nullptr), VX_ERROR_INVALID_ARGUMENT);

    // Removing a node with pending changes is safe to publish.
    VX_CHECK_EQ(vx_a11y_node_set_label(items[2], "gone soon"), VX_OK);
    VX_CHECK_EQ(vx_a11y_node_remove(items[2]), VX_OK);
    VX_CHECK_EQ(vx_a11y_tree_publish(tree), VX_OK);
    VX_CHECK_EQ(vx_a11y_tree_pending_count(tree), 0U);

    // Removing everything below the root.
    VX_CHECK_EQ(vx_a11y_node_remove(list), VX_OK);
    VX_CHECK_EQ(vx_a11y_tree_node_count(tree), 1U);
    vx_a11y_tree_destroy(tree);
}

void test_validation() {
    vx_a11y_tree *tree = nullptr;
    VX_CHECK_EQ(vx_a11y_tree_create(&tree), VX_OK);
    vx_a11y_node *root = vx_a11y_tree_root(tree);
    vx_a11y_node *input = nullptr;
    VX_CHECK_EQ(vx_a11y_node_add_child(root, VX_A11Y_ROLE_MULTILINE_TEXT_INPUT, &input), VX_OK);
    VX_CHECK_EQ(vx_a11y_node_add_child(root, 99U, nullptr), VX_ERROR_INVALID_ARGUMENT);

    // Invalid UTF-8 never reaches the platform (AccessKit would abort).
    VX_CHECK_EQ(vx_a11y_node_set_label(input, "bad \xC3("), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_a11y_node_set_value(input, "\xED\xA0\x80"), VX_ERROR_INVALID_ARGUMENT); // surrogate
    VX_CHECK_EQ(vx_a11y_node_set_value(input, "\xC0\xAF"), VX_ERROR_INVALID_ARGUMENT);     // overlong
    VX_CHECK_EQ(vx_a11y_node_set_value(input, "\xF4\x90\x80\x80"), VX_ERROR_INVALID_ARGUMENT);
    // Valid multi-script text is fine, and labels are cut on code points.
    VX_CHECK_EQ(vx_a11y_node_set_label(input, "\xD0\x9F\xD1\x80\xD0\xB8 \xE4\xBD\xA0\xE5\xA5\xBD \xF0\x9F\x98\x80"),
                VX_OK);
    char buf[4];
    VX_CHECK_EQ(vx_a11y_node_get_label(input, buf, sizeof(buf)), 18U);
    VX_CHECK(std::strcmp(buf, "\xD0\x9F") == 0); // 3 bytes fit, the 2nd letter does not

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const vx_rect bad_rect{0.0f, nan, 10.0f, 10.0f};
    VX_CHECK_EQ(vx_a11y_node_set_bounds(input, &bad_rect), VX_ERROR_INVALID_ARGUMENT);
    const vx_rect negative{0.0f, 0.0f, -1.0f, 10.0f};
    VX_CHECK_EQ(vx_a11y_node_set_bounds(input, &negative), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_a11y_node_set_state(input, 1U << 20U), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_a11y_tree_set_window_bounds(tree, &bad_rect, &bad_rect), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_a11y_tree_set_window_focused(tree, true), VX_OK);

    vx_surface_desc surface{};
    surface.struct_size = 4; // too small for this ABI
    VX_CHECK_EQ(vx_a11y_tree_attach(tree, &surface), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_a11y_tree_attach(tree, nullptr), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_a11y_tree_detach(tree), VX_OK); // not attached: no-op
    VX_CHECK_EQ(vx_a11y_tree_publish(nullptr), VX_ERROR_INVALID_ARGUMENT);
    vx_a11y_tree_destroy(tree);
    vx_a11y_tree_destroy(nullptr);
}

// A big tree built, changed and torn down quickly: exercises the id map
// and the iterative subtree removal (no recursion limit).
void test_deep_and_wide() {
    vx_a11y_tree *tree = nullptr;
    VX_CHECK_EQ(vx_a11y_tree_create(&tree), VX_OK);
    vx_a11y_node *parent = vx_a11y_tree_root(tree);
    vx_a11y_node *first = nullptr;
    for (int i = 0; i < 20000; ++i) { // a 20k-deep chain
        vx_a11y_node *child = nullptr;
        VX_CHECK_EQ(vx_a11y_node_add_child(parent, VX_A11Y_ROLE_GROUP, &child), VX_OK);
        first = first != nullptr ? first : child;
        parent = child;
    }
    vx_a11y_node *list = nullptr;
    VX_CHECK_EQ(vx_a11y_node_add_child(vx_a11y_tree_root(tree), VX_A11Y_ROLE_LIST, &list), VX_OK);
    for (int i = 0; i < 10000; ++i) { // a 10k-row list
        VX_CHECK_EQ(vx_a11y_node_add_child(list, VX_A11Y_ROLE_LIST_ITEM, nullptr), VX_OK);
    }
    VX_CHECK_EQ(vx_a11y_tree_node_count(tree), 30002U);
    VX_CHECK_EQ(vx_a11y_tree_publish(tree), VX_OK);
    VX_CHECK_EQ(vx_a11y_node_remove(first), VX_OK);
    VX_CHECK_EQ(vx_a11y_tree_node_count(tree), 10002U);
    vx_a11y_tree_destroy(tree);
}

} // namespace

int main() {
    test_a11y();
    test_dirty_tracking();
    test_validation();
    test_deep_and_wide();
    VX_TEST_MAIN_END();
}
