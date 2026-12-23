// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Links ONLY miyov-a11y (+ miyov-base): no window, no renderer.

#include "mv_test.hpp"

#include <miyov/a11y.h>

#include <cstring>
#include <limits>

namespace {

void test_a11y() {
    mv_a11y_tree *tree = nullptr;
    MV_CHECK_EQ(mv_a11y_tree_create(&tree), MV_OK);
    mv_a11y_node *root = mv_a11y_tree_root(tree);
    MV_CHECK_EQ(mv_a11y_node_get_role(root), static_cast<uint32_t>(MV_A11Y_ROLE_WINDOW));

    mv_a11y_node *button = nullptr;
    MV_CHECK_EQ(mv_a11y_node_add_child(root, MV_A11Y_ROLE_BUTTON, &button), MV_OK);
    MV_CHECK_EQ(mv_a11y_node_set_label(button, "Save changes"), MV_OK);
    MV_CHECK_EQ(mv_a11y_node_set_state(button, MV_A11Y_STATE_FOCUSABLE), MV_OK);

    char buf[5];
    MV_CHECK_EQ(mv_a11y_node_get_label(button, buf, sizeof(buf)), 12U);
    MV_CHECK(std::strcmp(buf, "Save") == 0); // truncated, NUL-terminated
    MV_CHECK(mv_a11y_node_get_id(button) != mv_a11y_node_get_id(root));
    MV_CHECK_EQ(mv_a11y_tree_node_count(tree), 2U);

    MV_CHECK_EQ(mv_a11y_node_add_action(button, MV_A11Y_ACTION_CLICK), MV_OK);
    MV_CHECK(mv_a11y_node_supports_action(button, MV_A11Y_ACTION_CLICK));
    MV_CHECK(!mv_a11y_node_supports_action(button, MV_A11Y_ACTION_INCREMENT));
    MV_CHECK_EQ(mv_a11y_node_add_action(button, 99U), MV_ERROR_INVALID_ARGUMENT);

    MV_CHECK_EQ(mv_a11y_tree_set_focus(tree, mv_a11y_node_get_id(button)), MV_OK);
    MV_CHECK_EQ(mv_a11y_tree_get_focus(tree), mv_a11y_node_get_id(button));
    MV_CHECK_EQ(mv_a11y_tree_set_focus(tree, 12345U), MV_ERROR_NOT_FOUND);
    MV_CHECK_EQ(mv_a11y_tree_set_focus(tree, 0U), MV_OK);

    MV_CHECK_EQ(mv_a11y_tree_set_action_handler(tree, nullptr, nullptr), MV_OK);
    mv_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    surface.kind = MV_SURFACE_HEADLESS;
    MV_CHECK_EQ(mv_a11y_tree_attach(tree, &surface), MV_ERROR_UNSUPPORTED); // no OS window
    MV_CHECK(!mv_a11y_tree_is_active(tree));
    MV_CHECK_EQ(mv_a11y_tree_publish(tree), MV_OK); // not attached: nothing to send
    MV_CHECK_EQ(mv_a11y_tree_pending_count(tree), 0U);
    mv_a11y_tree_destroy(tree);
}

// Every change marks exactly the nodes an incremental AccessKit update needs.
void test_dirty_tracking() {
    mv_a11y_tree *tree = nullptr;
    MV_CHECK_EQ(mv_a11y_tree_create(&tree), MV_OK);
    mv_a11y_node *root = mv_a11y_tree_root(tree);
    MV_CHECK_EQ(mv_a11y_tree_pending_count(tree), 0U);

    mv_a11y_node *list = nullptr;
    MV_CHECK_EQ(mv_a11y_node_add_child(root, MV_A11Y_ROLE_LIST, &list), MV_OK);
    MV_CHECK_EQ(mv_a11y_tree_pending_count(tree), 2U); // the new node and its parent
    MV_CHECK_EQ(mv_a11y_tree_publish(tree), MV_OK);
    MV_CHECK_EQ(mv_a11y_tree_pending_count(tree), 0U);

    // Same value again: no change, nothing queued.
    MV_CHECK_EQ(mv_a11y_node_set_label(list, ""), MV_OK);
    const mv_rect zero{0.0f, 0.0f, 0.0f, 0.0f};
    MV_CHECK_EQ(mv_a11y_node_set_bounds(list, &zero), MV_OK);
    MV_CHECK_EQ(mv_a11y_node_set_state(list, 0U), MV_OK);
    MV_CHECK_EQ(mv_a11y_tree_pending_count(tree), 0U);

    // Several changes to one node queue it once.
    MV_CHECK_EQ(mv_a11y_node_set_label(list, "Files"), MV_OK);
    MV_CHECK_EQ(mv_a11y_node_set_value(list, "3 items"), MV_OK);
    MV_CHECK_EQ(mv_a11y_node_set_description(list, "Recently opened"), MV_OK);
    const mv_rect r{10.0f, 20.0f, 200.0f, 300.0f};
    MV_CHECK_EQ(mv_a11y_node_set_bounds(list, &r), MV_OK);
    MV_CHECK_EQ(mv_a11y_tree_pending_count(tree), 1U);
    MV_CHECK_EQ(mv_a11y_tree_publish(tree), MV_OK);

    // A scale change re-sends the root (it carries the DPI transform).
    MV_CHECK_EQ(mv_a11y_tree_set_scale(tree, 1.5f), MV_OK);
    MV_CHECK_EQ(mv_a11y_tree_pending_count(tree), 1U);
    MV_CHECK_EQ(mv_a11y_tree_set_scale(tree, 0.0f), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_a11y_tree_publish(tree), MV_OK);

    // Remove a subtree: nodes go away, the parent is queued, focus inside
    // the subtree falls back to the root (reported as 0).
    mv_a11y_node *items[3] = {};
    for (auto &item : items) {
        MV_CHECK_EQ(mv_a11y_node_add_child(list, MV_A11Y_ROLE_LIST_ITEM, &item), MV_OK);
    }
    mv_a11y_node *nested = nullptr;
    MV_CHECK_EQ(mv_a11y_node_add_child(items[1], MV_A11Y_ROLE_BUTTON, &nested), MV_OK);
    MV_CHECK_EQ(mv_a11y_tree_node_count(tree), 6U);
    MV_CHECK_EQ(mv_a11y_tree_set_focus(tree, mv_a11y_node_get_id(nested)), MV_OK);
    MV_CHECK_EQ(mv_a11y_tree_publish(tree), MV_OK);
    const mv_a11y_node_id removed_id = mv_a11y_node_get_id(items[1]);
    MV_CHECK_EQ(mv_a11y_node_remove(items[1]), MV_OK);
    MV_CHECK_EQ(mv_a11y_tree_node_count(tree), 4U);
    MV_CHECK_EQ(mv_a11y_tree_pending_count(tree), 1U); // the list
    MV_CHECK_EQ(mv_a11y_tree_get_focus(tree), 0U);
    MV_CHECK_EQ(mv_a11y_tree_set_focus(tree, removed_id), MV_ERROR_NOT_FOUND);
    MV_CHECK_EQ(mv_a11y_node_remove(root), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_a11y_node_remove(nullptr), MV_ERROR_INVALID_ARGUMENT);

    // Removing a node with pending changes is safe to publish.
    MV_CHECK_EQ(mv_a11y_node_set_label(items[2], "gone soon"), MV_OK);
    MV_CHECK_EQ(mv_a11y_node_remove(items[2]), MV_OK);
    MV_CHECK_EQ(mv_a11y_tree_publish(tree), MV_OK);
    MV_CHECK_EQ(mv_a11y_tree_pending_count(tree), 0U);

    // Removing everything below the root.
    MV_CHECK_EQ(mv_a11y_node_remove(list), MV_OK);
    MV_CHECK_EQ(mv_a11y_tree_node_count(tree), 1U);
    mv_a11y_tree_destroy(tree);
}

void test_validation() {
    mv_a11y_tree *tree = nullptr;
    MV_CHECK_EQ(mv_a11y_tree_create(&tree), MV_OK);
    mv_a11y_node *root = mv_a11y_tree_root(tree);
    mv_a11y_node *input = nullptr;
    MV_CHECK_EQ(mv_a11y_node_add_child(root, MV_A11Y_ROLE_MULTILINE_TEXT_INPUT, &input), MV_OK);
    MV_CHECK_EQ(mv_a11y_node_add_child(root, 99U, nullptr), MV_ERROR_INVALID_ARGUMENT);

    // Invalid UTF-8 never reaches the platform (AccessKit would abort).
    MV_CHECK_EQ(mv_a11y_node_set_label(input, "bad \xC3("), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_a11y_node_set_value(input, "\xED\xA0\x80"), MV_ERROR_INVALID_ARGUMENT); // surrogate
    MV_CHECK_EQ(mv_a11y_node_set_value(input, "\xC0\xAF"), MV_ERROR_INVALID_ARGUMENT);     // overlong
    MV_CHECK_EQ(mv_a11y_node_set_value(input, "\xF4\x90\x80\x80"), MV_ERROR_INVALID_ARGUMENT);
    // Valid multi-script text is fine, and labels are cut on code points.
    MV_CHECK_EQ(mv_a11y_node_set_label(input, "\xD0\x9F\xD1\x80\xD0\xB8 \xE4\xBD\xA0\xE5\xA5\xBD \xF0\x9F\x98\x80"),
                MV_OK);
    char buf[4];
    MV_CHECK_EQ(mv_a11y_node_get_label(input, buf, sizeof(buf)), 18U);
    MV_CHECK(std::strcmp(buf, "\xD0\x9F") == 0); // 3 bytes fit, the 2nd letter does not

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const mv_rect bad_rect{0.0f, nan, 10.0f, 10.0f};
    MV_CHECK_EQ(mv_a11y_node_set_bounds(input, &bad_rect), MV_ERROR_INVALID_ARGUMENT);
    const mv_rect negative{0.0f, 0.0f, -1.0f, 10.0f};
    MV_CHECK_EQ(mv_a11y_node_set_bounds(input, &negative), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_a11y_node_set_state(input, 1U << 20U), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_a11y_tree_set_window_bounds(tree, &bad_rect, &bad_rect), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_a11y_tree_set_window_focused(tree, true), MV_OK);

    mv_surface_desc surface{};
    surface.struct_size = 4; // too small for this ABI
    MV_CHECK_EQ(mv_a11y_tree_attach(tree, &surface), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_a11y_tree_attach(tree, nullptr), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_a11y_tree_detach(tree), MV_OK); // not attached: no-op
    MV_CHECK_EQ(mv_a11y_tree_publish(nullptr), MV_ERROR_INVALID_ARGUMENT);
    mv_a11y_tree_destroy(tree);
    mv_a11y_tree_destroy(nullptr);
}

// A big tree built, changed and torn down quickly: exercises the id map
// and the iterative subtree removal (no recursion limit).
void test_deep_and_wide() {
    mv_a11y_tree *tree = nullptr;
    MV_CHECK_EQ(mv_a11y_tree_create(&tree), MV_OK);
    mv_a11y_node *parent = mv_a11y_tree_root(tree);
    mv_a11y_node *first = nullptr;
    for (int i = 0; i < 20000; ++i) { // a 20k-deep chain
        mv_a11y_node *child = nullptr;
        MV_CHECK_EQ(mv_a11y_node_add_child(parent, MV_A11Y_ROLE_GROUP, &child), MV_OK);
        first = first != nullptr ? first : child;
        parent = child;
    }
    mv_a11y_node *list = nullptr;
    MV_CHECK_EQ(mv_a11y_node_add_child(mv_a11y_tree_root(tree), MV_A11Y_ROLE_LIST, &list), MV_OK);
    for (int i = 0; i < 10000; ++i) { // a 10k-row list
        MV_CHECK_EQ(mv_a11y_node_add_child(list, MV_A11Y_ROLE_LIST_ITEM, nullptr), MV_OK);
    }
    MV_CHECK_EQ(mv_a11y_tree_node_count(tree), 30002U);
    MV_CHECK_EQ(mv_a11y_tree_publish(tree), MV_OK);
    MV_CHECK_EQ(mv_a11y_node_remove(first), MV_OK);
    MV_CHECK_EQ(mv_a11y_tree_node_count(tree), 10002U);
    mv_a11y_tree_destroy(tree);
}

} // namespace

void test_text_runs() {
    mv_a11y_tree *tree = nullptr;
    MV_CHECK(mv_a11y_tree_create(&tree) == MV_OK);
    mv_a11y_node *doc = nullptr;
    MV_CHECK(mv_a11y_node_add_child(mv_a11y_tree_root(tree), MV_A11Y_ROLE_MULTILINE_TEXT_INPUT, &doc) == MV_OK);
    MV_CHECK(mv_a11y_tree_publish(tree) == MV_OK);
    MV_CHECK(mv_a11y_tree_pending_count(tree) == 0);

    // "Hi \xF0\x9F\x91\x8D\n" (Hi, space, thumbs up, newline) and an RTL line.
    const char line0[] = "Hi \xF0\x9F\x91\x8D\n";
    const uint8_t len0[] = {1, 1, 1, 4, 1};
    const float pos0[] = {0.0f, 8.0f, 14.0f, 18.0f, 40.0f};
    const float wid0[] = {8.0f, 6.0f, 4.0f, 22.0f, 0.0f};
    const uint8_t words0[] = {0, 3};
    const char line1[] = "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D"; // shalom, 4 letters
    const uint8_t len1[] = {2, 2, 2, 2};
    mv_a11y_text_run runs[2]{};
    runs[0].struct_size = sizeof(mv_a11y_text_run);
    runs[0].direction = MV_A11Y_TEXT_LTR;
    runs[0].text_utf8 = line0;
    runs[0].text_length = sizeof(line0) - 1;
    runs[0].bounds = mv_rect{10.0f, 20.0f, 40.0f, 18.0f};
    runs[0].char_lengths = len0;
    runs[0].char_positions = pos0;
    runs[0].char_widths = wid0;
    runs[0].word_starts = words0;
    runs[0].char_count = 5;
    runs[0].word_count = 2;
    runs[1].struct_size = sizeof(mv_a11y_text_run);
    runs[1].direction = MV_A11Y_TEXT_RTL;
    runs[1].text_utf8 = line1;
    runs[1].text_length = sizeof(line1) - 1;
    runs[1].bounds = mv_rect{10.0f, 38.0f, 30.0f, 18.0f};
    runs[1].char_lengths = len1;
    runs[1].char_count = 4;
    MV_CHECK(mv_a11y_node_set_text_runs(doc, runs, 2) == MV_OK);
    MV_CHECK(mv_a11y_node_get_text_run_count(doc) == 2);
    MV_CHECK(mv_a11y_tree_pending_count(tree) == 1); // only the text node is queued
    MV_CHECK(mv_a11y_tree_node_count(tree) == 2);    // runs are not miyov nodes

    // Selection: caret after the last letter of the RTL run is valid,
    // one past it is not.
    mv_a11y_text_position anchor{0, 1};
    mv_a11y_text_position focus{1, 4};
    mv_a11y_text_position got_a{};
    mv_a11y_text_position got_f{};
    MV_CHECK(mv_a11y_node_get_text_selection(doc, &got_a, &got_f) == MV_ERROR_NOT_FOUND);
    MV_CHECK(mv_a11y_node_set_text_selection(doc, anchor, focus) == MV_OK);
    MV_CHECK(mv_a11y_node_get_text_selection(doc, &got_a, &got_f) == MV_OK);
    MV_CHECK(got_a.run == 0 && got_a.character == 1 && got_f.run == 1 && got_f.character == 4);
    MV_CHECK(mv_a11y_node_set_text_selection(doc, anchor, mv_a11y_text_position{1, 5}) == MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK(mv_a11y_node_set_text_selection(doc, mv_a11y_text_position{2, 0}, focus) == MV_ERROR_INVALID_ARGUMENT);

    // Invalid runs are refused and leave the node as it was.
    mv_a11y_text_run bad = runs[0];
    const uint8_t cut[] = {1, 1, 1, 2, 2, 1}; // splits the emoji's UTF-8 sequence
    bad.char_lengths = cut;
    bad.char_count = 6;
    bad.char_positions = nullptr;
    bad.char_widths = nullptr;
    MV_CHECK(mv_a11y_node_set_text_runs(doc, &bad, 1) == MV_ERROR_INVALID_ARGUMENT);
    bad = runs[0];
    const uint8_t short_sum[] = {1, 1, 1, 4};
    bad.char_lengths = short_sum;
    bad.char_count = 4;
    bad.char_positions = nullptr;
    bad.char_widths = nullptr;
    MV_CHECK(mv_a11y_node_set_text_runs(doc, &bad, 1) == MV_ERROR_INVALID_ARGUMENT);
    bad = runs[0];
    const uint8_t unordered[] = {3, 0};
    bad.word_starts = unordered;
    MV_CHECK(mv_a11y_node_set_text_runs(doc, &bad, 1) == MV_ERROR_INVALID_ARGUMENT);
    bad = runs[0];
    const char broken[] = "Hi \xF0\x9F\x91\n\n"; // truncated emoji
    bad.text_utf8 = broken;
    MV_CHECK(mv_a11y_node_set_text_runs(doc, &bad, 1) == MV_ERROR_INVALID_ARGUMENT);
    bad = runs[0];
    bad.struct_size = 8;
    MV_CHECK(mv_a11y_node_set_text_runs(doc, &bad, 1) == MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK(mv_a11y_node_get_text_run_count(doc) == 2);
    MV_CHECK(mv_a11y_node_get_text_selection(doc, nullptr, nullptr) == MV_OK);

    // Fewer runs: a selection that no longer fits is dropped.
    MV_CHECK(mv_a11y_node_set_text_runs(doc, runs, 1) == MV_OK);
    MV_CHECK(mv_a11y_node_get_text_selection(doc, nullptr, nullptr) == MV_ERROR_NOT_FOUND);

    // An empty input is one empty run with a caret at 0.
    mv_a11y_text_run empty{};
    empty.struct_size = sizeof(empty);
    empty.bounds = mv_rect{10.0f, 20.0f, 0.0f, 18.0f};
    MV_CHECK(mv_a11y_node_set_text_runs(doc, &empty, 1) == MV_OK);
    MV_CHECK(mv_a11y_node_set_text_selection(doc, mv_a11y_text_position{0, 0}, mv_a11y_text_position{0, 0}) == MV_OK);
    MV_CHECK(mv_a11y_node_clear_text_selection(doc) == MV_OK);
    MV_CHECK(mv_a11y_node_set_text_runs(doc, nullptr, 0) == MV_OK);
    MV_CHECK(mv_a11y_node_get_text_run_count(doc) == 0);

    MV_CHECK(mv_a11y_node_add_action(doc, MV_A11Y_ACTION_SET_TEXT_SELECTION) == MV_OK);
    MV_CHECK(mv_a11y_node_supports_action(doc, MV_A11Y_ACTION_SET_TEXT_SELECTION));
    MV_CHECK(mv_a11y_tree_publish(tree) == MV_OK);
    mv_a11y_tree_destroy(tree);
}

void test_language() {
    mv_a11y_tree *tree = nullptr;
    MV_CHECK_EQ(mv_a11y_tree_create(&tree), MV_OK);
    mv_a11y_node *root = mv_a11y_tree_root(tree);
    mv_a11y_node *label = nullptr;
    MV_CHECK_EQ(mv_a11y_node_add_child(root, MV_A11Y_ROLE_LABEL, &label), MV_OK);
    MV_CHECK_EQ(mv_a11y_tree_publish(tree), MV_OK);

    char buf[32];
    MV_CHECK_EQ(mv_a11y_node_get_language(root, buf, sizeof(buf)), 0U);
    MV_CHECK_EQ(mv_a11y_node_set_language(root, "uz-Latn"), MV_OK);
    MV_CHECK_EQ(mv_a11y_tree_pending_count(tree), 1U); // descendants inherit it
    MV_CHECK_EQ(mv_a11y_node_get_language(root, buf, sizeof(buf)), 7U);
    MV_CHECK(std::strcmp(buf, "uz-Latn") == 0);
    MV_CHECK_EQ(mv_a11y_node_get_language(label, buf, sizeof(buf)), 0U); // its own: none
    MV_CHECK_EQ(mv_a11y_tree_publish(tree), MV_OK);
    MV_CHECK_EQ(mv_a11y_node_set_language(root, "uz-Latn"), MV_OK);
    MV_CHECK_EQ(mv_a11y_tree_pending_count(tree), 0U); // unchanged

    for (const char *good : {"de", "pt-BR", "es-419", "zh-Hant-TW", "de-DE-u-co-phonebk"}) {
        MV_CHECK_EQ(mv_a11y_node_set_language(label, good), MV_OK);
    }
    for (const char *bad : {"d", "de_DE", "de-", "-de", "de--DE", "German language", "1de", "de-DE.UTF-8", "abcdefghi",
                            "\xC3\xA9n"}) {
        MV_CHECK_EQ(mv_a11y_node_set_language(label, bad), MV_ERROR_INVALID_ARGUMENT);
    }
    MV_CHECK_EQ(mv_a11y_node_get_language(label, nullptr, 0), std::strlen("de-DE-u-co-phonebk")); // kept
    MV_CHECK_EQ(mv_a11y_node_set_language(label, nullptr), MV_OK);
    MV_CHECK_EQ(mv_a11y_node_get_language(label, buf, sizeof(buf)), 0U);
    MV_CHECK_EQ(mv_a11y_node_set_language(nullptr, "de"), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK_EQ(mv_a11y_node_get_language(nullptr, buf, sizeof(buf)), 0U);
    mv_a11y_tree_destroy(tree);
}

int main() {
    test_a11y();
    test_dirty_tracking();
    test_validation();
    test_deep_and_wide();
    test_text_runs();
    test_language();
    MV_TEST_MAIN_END();
}
