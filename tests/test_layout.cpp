// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Links ONLY vexel-layout (+ vexel-base): no window, no renderer, no text.
// Expected values follow what a CSS engine produces for the same boxes
// with `box-sizing: border-box`.

#include "vx_test.hpp"

#include <vexel/layout.h>

#include <cmath>
#include <vector>

namespace {

// RAII owner for a test tree: destroying the root destroys its subtree.
class Tree {
  public:
    Tree() { vx_layout_node_create(&root_); }
    ~Tree() { vx_layout_node_destroy(root_); }
    Tree(const Tree &) = delete;
    Tree &operator=(const Tree &) = delete;
    vx_layout_node *root() const { return root_; }

  private:
    vx_layout_node *root_ = nullptr;
};

vx_layout_style style() {
    vx_layout_style s;
    vx_layout_style_init(&s);
    return s;
}

vx_dimension pt(float v) { return vx_dimension{v, VX_UNIT_POINTS}; }
vx_dimension pct(float v) { return vx_dimension{v, VX_UNIT_PERCENT}; }

vx_layout_node *add(vx_layout_node *parent, const vx_layout_style &s) {
    vx_layout_node *n = nullptr;
    vx_layout_node_create(&n);
    vx_layout_node_set_style(n, &s);
    vx_layout_node_append_child(parent, n);
    return n;
}

vx_layout_node *box(vx_layout_node *parent, float w, float h) {
    vx_layout_style s = style();
    s.width = pt(w);
    s.height = pt(h);
    return add(parent, s);
}

vx_rect frame(const vx_layout_node *n) {
    vx_rect r{};
    vx_layout_node_get_frame(n, &r);
    return r;
}

bool near(float a, float b) { return std::fabs(a - b) < 0.01f; }

#define CHECK_FRAME(node, X, Y, W, H)                                                              \
    do {                                                                                           \
        const vx_rect r_ = frame(node);                                                            \
        if (!(near(r_.x, X) && near(r_.y, Y) && near(r_.width, W) && near(r_.height, H))) {        \
            std::fprintf(stderr, "%s:%d: frame (%g %g %g %g) != (%g %g %g %g)\n", __FILE__,        \
                         __LINE__, static_cast<double>(r_.x), static_cast<double>(r_.y),           \
                         static_cast<double>(r_.width), static_cast<double>(r_.height),            \
                         static_cast<double>(X), static_cast<double>(Y), static_cast<double>(W),   \
                         static_cast<double>(H));                                                  \
            ++vx_test::failures();                                                                 \
        }                                                                                          \
    } while (0)

void set(vx_layout_node *n, const vx_layout_style &s) { vx_layout_node_set_style(n, &s); }

void compute(vx_layout_node *root, float w, float h) {
    VX_CHECK_EQ(vx_layout_compute(root, vx_size{w, h}), VX_OK);
}

// "Text": 10 px per character, wraps at word boundaries of 5-character words.
struct FakeText {
    int words;
};

vx_size measure_text(vx_layout_node *node, vx_size available, void *) {
    const auto *t = static_cast<const FakeText *>(vx_layout_node_get_measure_userdata(node));
    const float word = 50.0f;
    const float space = 10.0f;
    const float full = static_cast<float>(t->words) * word + static_cast<float>(t->words - 1) * space;
    if (available.width >= full) {
        return vx_size{full, 20.0f};
    }
    int per_line = static_cast<int>((available.width + space) / (word + space));
    if (per_line < 1) {
        per_line = 1;
    }
    const int lines = (t->words + per_line - 1) / per_line;
    const float w = static_cast<float>(per_line) * word + static_cast<float>(per_line - 1) * space;
    return vx_size{w, 20.0f * static_cast<float>(lines)};
}

// ---- tree API ------------------------------------------------------------------

void test_tree_ownership() {
    vx_layout_node *root = nullptr;
    VX_CHECK_EQ(vx_layout_node_create(&root), VX_OK);
    vx_layout_node *a = nullptr;
    vx_layout_node *b = nullptr;
    vx_layout_node *c = nullptr;
    vx_layout_node_create(&a);
    vx_layout_node_create(&b);
    vx_layout_node_create(&c);

    VX_CHECK_EQ(vx_layout_node_append_child(root, a), VX_OK);
    VX_CHECK_EQ(vx_layout_node_append_child(root, b), VX_OK);
    VX_CHECK_EQ(vx_layout_node_append_child(root, a), VX_ERROR_INVALID_STATE);
    VX_CHECK_EQ(vx_layout_node_append_child(a, root), VX_ERROR_INVALID_ARGUMENT); // cycle
    VX_CHECK_EQ(vx_layout_node_insert_child(root, c, 1), VX_OK);
    VX_CHECK(vx_layout_node_child_at(root, 1) == c);
    VX_CHECK(vx_layout_node_parent(c) == root);
    VX_CHECK_EQ(vx_layout_node_child_count(root), 3U);
    VX_CHECK(vx_layout_node_child_at(root, 2) == b);
    VX_CHECK(vx_layout_node_child_at(root, 3) == nullptr);

    VX_CHECK_EQ(vx_layout_node_remove_child(root, b), VX_OK);
    VX_CHECK_EQ(vx_layout_node_remove_child(root, b), VX_ERROR_NOT_FOUND);
    VX_CHECK(vx_layout_node_parent(b) == nullptr);
    vx_layout_node_destroy(b); // caller owns it again
    vx_layout_node_destroy(a); // destroying an attached child detaches it
    VX_CHECK_EQ(vx_layout_node_child_count(root), 1U);
    vx_layout_node_destroy(root); // destroys c
}

void test_style_and_dirty() {
    Tree t;
    vx_layout_node *child = box(t.root(), 10, 10);

    vx_layout_style s = style();
    VX_CHECK_EQ(s.struct_size, static_cast<uint32_t>(sizeof(vx_layout_style)));
    VX_CHECK_EQ(s.direction, static_cast<uint32_t>(VX_FLEX_ROW));
    VX_CHECK_EQ(s.align_items, static_cast<uint32_t>(VX_ALIGN_AUTO));
    s.direction = VX_FLEX_COLUMN;
    s.row_gap = 4.0f;
    VX_CHECK_EQ(vx_layout_node_set_style(child, &s), VX_OK);
    vx_layout_style out;
    VX_CHECK_EQ(vx_layout_node_get_style(child, &out), VX_OK);
    VX_CHECK_EQ(out.direction, static_cast<uint32_t>(VX_FLEX_COLUMN));
    VX_CHECK(vx_layout_node_is_dirty(t.root())); // dirtiness propagates up

    vx_layout_style bad = s;
    bad.struct_size = 4; // foreign/older ABI
    VX_CHECK_EQ(vx_layout_node_set_style(child, &bad), VX_ERROR_INVALID_ARGUMENT);
    bad = s;
    bad.flex_grow = -1.0f;
    VX_CHECK_EQ(vx_layout_node_set_style(child, &bad), VX_ERROR_INVALID_ARGUMENT);
    bad = s;
    bad.width = pt(NAN);
    VX_CHECK_EQ(vx_layout_node_set_style(child, &bad), VX_ERROR_INVALID_ARGUMENT);
    bad = s;
    bad.direction = 99;
    VX_CHECK_EQ(vx_layout_node_set_style(child, &bad), VX_ERROR_INVALID_ARGUMENT);

    VX_CHECK_EQ(vx_layout_compute(t.root(), vx_size{100, 50}), VX_OK);
    VX_CHECK(!vx_layout_node_is_dirty(t.root()));
    VX_CHECK(!vx_layout_node_is_dirty(child));
    VX_CHECK_EQ(vx_layout_compute(t.root(), vx_size{-1, 0}), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_layout_compute(t.root(), vx_size{NAN, 0}), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_layout_compute(child, vx_size{10, 10}), VX_ERROR_INVALID_ARGUMENT); // not a root
    VX_CHECK_EQ(vx_layout_compute(nullptr, vx_size{10, 10}), VX_ERROR_INVALID_ARGUMENT);

    vx_grid_track tracks[2] = {};
    VX_CHECK_EQ(vx_layout_node_set_grid_template(t.root(), VX_GRID_COLUMNS, tracks, 2), VX_OK);
    VX_CHECK_EQ(vx_layout_node_set_grid_template(t.root(), 7, tracks, 2), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_layout_node_set_grid_template(t.root(), VX_GRID_ROWS, nullptr, 2),
                VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK_EQ(vx_layout_node_set_grid_template(t.root(), VX_GRID_ROWS, nullptr, 0), VX_OK);
}

// ---- flexbox ---------------------------------------------------------------------

void test_flex_row_basics() {
    Tree t;
    vx_layout_node *a = box(t.root(), 50, 20);
    vx_layout_node *b = box(t.root(), 30, 40);
    compute(t.root(), 200, 100);
    CHECK_FRAME(t.root(), 0, 0, 200, 100);
    CHECK_FRAME(a, 0, 0, 50, 20);
    CHECK_FRAME(b, 50, 0, 30, 40);

    // align-items: stretch fills auto heights only.
    vx_layout_style s = style();
    s.width = pt(50);
    set(a, s);
    compute(t.root(), 200, 100);
    CHECK_FRAME(a, 0, 0, 50, 100);
    CHECK_FRAME(b, 50, 0, 30, 40);
}

void test_flex_grow_shrink() {
    Tree t;
    vx_layout_style s = style();
    s.flex_grow = 1.0f;
    s.height = pt(10);
    vx_layout_node *a = add(t.root(), s);
    s.flex_grow = 3.0f;
    vx_layout_node *b = add(t.root(), s);
    compute(t.root(), 200, 10);
    CHECK_FRAME(a, 0, 0, 50, 10);
    CHECK_FRAME(b, 50, 0, 150, 10);

    // Shrink is weighted by basis: 300 + 100 into 200 -> overflow 200, a loses 150.
    Tree t2;
    vx_layout_node *c = box(t2.root(), 300, 10);
    vx_layout_node *d = box(t2.root(), 100, 10);
    compute(t2.root(), 200, 10);
    CHECK_FRAME(c, 0, 0, 150, 10);
    CHECK_FRAME(d, 150, 0, 50, 10);

    // flex-shrink: 0 keeps its size and overflows.
    s = style();
    s.width = pt(300);
    s.height = pt(10);
    s.flex_shrink = 0.0f;
    set(c, s);
    compute(t2.root(), 200, 10);
    CHECK_FRAME(c, 0, 0, 300, 10);
    CHECK_FRAME(d, 300, 0, 0, 10);
}

void test_flex_min_max_freeze() {
    // grow with a max: the frozen item's leftover goes to the others.
    Tree t;
    vx_layout_style s = style();
    s.flex_grow = 1.0f;
    s.max_width = pt(40);
    vx_layout_node *a = add(t.root(), s);
    s.max_width = vx_dimension{0, VX_UNIT_AUTO};
    vx_layout_node *b = add(t.root(), s);
    vx_layout_node *c = add(t.root(), s);
    compute(t.root(), 300, 10);
    CHECK_FRAME(a, 0, 0, 40, 10);
    CHECK_FRAME(b, 40, 0, 130, 10);
    CHECK_FRAME(c, 170, 0, 130, 10);

    // min-width beats max-width (CSS), and beats shrinking.
    s = style();
    s.width = pt(100);
    s.min_width = pt(80);
    s.max_width = pt(60);
    set(a, s);
    set(b, style());
    set(c, style());
    compute(t.root(), 50, 10);
    CHECK_FRAME(a, 0, 0, 80, 10);
}

void test_flex_fractional_grow_sum() {
    // Sum of grow factors < 1: only that fraction of the free space is used.
    Tree t;
    vx_layout_style s = style();
    s.flex_grow = 0.25f;
    s.flex_basis = pt(0);
    vx_layout_node *a = add(t.root(), s);
    vx_layout_node *b = add(t.root(), s);
    compute(t.root(), 200, 10);
    CHECK_FRAME(a, 0, 0, 50, 10);
    CHECK_FRAME(b, 50, 0, 50, 10);
}

void test_flex_justify_content() {
    const struct {
        uint32_t justify;
        float x0, x1, x2;
    } cases[] = {
        {VX_ALIGN_START, 0, 20, 40},       {VX_ALIGN_END, 140, 160, 180},
        {VX_ALIGN_CENTER, 70, 90, 110},    {VX_ALIGN_SPACE_BETWEEN, 0, 90, 180},
        {VX_ALIGN_SPACE_AROUND, 23.333f, 90, 156.667f},
        {VX_ALIGN_SPACE_EVENLY, 35, 90, 145},
    };
    for (const auto &cs : cases) {
        Tree t;
        vx_layout_style s = style();
        s.justify_content = cs.justify;
        set(t.root(), s);
        vx_layout_node *a = box(t.root(), 20, 10);
        vx_layout_node *b = box(t.root(), 20, 10);
        vx_layout_node *c = box(t.root(), 20, 10);
        compute(t.root(), 200, 10);
        VX_CHECK(near(frame(a).x, cs.x0));
        VX_CHECK(near(frame(b).x, cs.x1));
        VX_CHECK(near(frame(c).x, cs.x2));
    }
    // Negative free space: space-between falls back to start, space-around to center.
    Tree t;
    vx_layout_style s = style();
    s.justify_content = VX_ALIGN_SPACE_AROUND;
    set(t.root(), s);
    s = style();
    s.width = pt(150);
    s.height = pt(10);
    s.flex_shrink = 0.0f;
    vx_layout_node *a = add(t.root(), s);
    compute(t.root(), 100, 10);
    CHECK_FRAME(a, -25, 0, 150, 10);
}

void test_flex_column_and_reverse() {
    Tree t;
    vx_layout_style s = style();
    s.direction = VX_FLEX_COLUMN_REVERSE;
    s.align_items = VX_ALIGN_CENTER;
    s.padding = vx_edges{5, 5, 5, 5};
    set(t.root(), s);
    vx_layout_node *a = box(t.root(), 20, 10);
    vx_layout_node *b = box(t.root(), 40, 30);
    compute(t.root(), 100, 100);
    CHECK_FRAME(a, 40, 85, 20, 10);
    CHECK_FRAME(b, 30, 55, 40, 30);

    s.direction = VX_FLEX_ROW_REVERSE;
    s.align_items = VX_ALIGN_END;
    set(t.root(), s);
    vx_layout_style m = style();
    m.width = pt(20);
    m.height = pt(10);
    m.margin = vx_edges{1, 2, 3, 4}; // left top right bottom
    set(a, m);
    compute(t.root(), 100, 100);
    // Reversed: the first item sits at the right; its right margin (3) is at the start.
    CHECK_FRAME(a, 100 - 5 - 3 - 20, 100 - 5 - 4 - 10, 20, 10);
    CHECK_FRAME(b, 100 - 5 - 3 - 20 - 1 - 40, 100 - 5 - 30, 40, 30);
}

void test_flex_wrap_and_align_content() {
    Tree t;
    vx_layout_style s = style();
    s.wrap = VX_FLEX_WRAP;
    s.column_gap = 10;
    s.row_gap = 5;
    s.align_content = VX_ALIGN_START;
    set(t.root(), s);
    std::vector<vx_layout_node *> items;
    for (int i = 0; i < 5; ++i) {
        items.push_back(box(t.root(), 40, 20));
    }
    compute(t.root(), 100, 200); // two per line: 40 + 10 + 40 = 90
    CHECK_FRAME(items[0], 0, 0, 40, 20);
    CHECK_FRAME(items[1], 50, 0, 40, 20);
    CHECK_FRAME(items[2], 0, 25, 40, 20);
    CHECK_FRAME(items[4], 0, 50, 40, 20);

    s.align_content = VX_ALIGN_SPACE_BETWEEN;
    set(t.root(), s);
    compute(t.root(), 100, 200);
    CHECK_FRAME(items[4], 0, 180, 40, 20);

    s.wrap = VX_FLEX_WRAP_REVERSE;
    s.align_content = VX_ALIGN_START;
    set(t.root(), s);
    compute(t.root(), 100, 200);
    CHECK_FRAME(items[0], 0, 180, 40, 20); // first line at the cross end
    CHECK_FRAME(items[4], 0, 130, 40, 20);

    // Default align-content (normal = stretch): lines share the free space.
    s.wrap = VX_FLEX_WRAP;
    s.align_content = VX_ALIGN_AUTO;
    s.row_gap = 0;
    set(t.root(), s);
    compute(t.root(), 100, 120); // 3 lines of 20 -> each 40 tall
    CHECK_FRAME(items[2], 0, 40, 40, 20); // fixed height, start-aligned inside its line
}

void test_flex_auto_margins() {
    Tree t;
    vx_layout_node *a = box(t.root(), 20, 20);
    vx_layout_node *b = box(t.root(), 20, 20);
    vx_layout_style s = style();
    s.width = pt(20);
    s.height = pt(20);
    s.margin_auto = VX_MARGIN_AUTO_LEFT; // pushes b to the end
    set(b, s);
    compute(t.root(), 200, 100);
    CHECK_FRAME(a, 0, 0, 20, 20);
    CHECK_FRAME(b, 180, 0, 20, 20);

    s.margin_auto = VX_MARGIN_AUTO_LEFT | VX_MARGIN_AUTO_RIGHT | VX_MARGIN_AUTO_TOP |
                    VX_MARGIN_AUTO_BOTTOM; // centered both ways
    set(a, s);
    set(b, style());
    vx_layout_node_remove_child(t.root(), b);
    vx_layout_node_destroy(b);
    compute(t.root(), 200, 100);
    CHECK_FRAME(a, 90, 40, 20, 20);
}

void test_flex_min_content_auto_minimum() {
    // A text item can't shrink below its longest word (automatic minimum size).
    Tree t;
    FakeText text{4}; // full width 230, min-content 50
    vx_layout_style s = style();
    vx_layout_node *label = add(t.root(), s);
    vx_layout_node_set_measure(label, measure_text, &text);
    vx_layout_style fs = style();
    fs.width = pt(150);
    fs.height = pt(10);
    fs.flex_shrink = 0.0f;
    vx_layout_node *fixed = add(t.root(), fs);
    compute(t.root(), 100, 100);
    CHECK_FRAME(label, 0, 0, 50, 100); // stretched in the cross axis
    CHECK_FRAME(fixed, 50, 0, 150, 10);

    // A specified width smaller than the content is the automatic minimum.
    s.width = pt(30);
    set(label, s);
    compute(t.root(), 100, 100);
    CHECK_FRAME(label, 0, 0, 30, 100);

    // min-width: 0 lets it shrink to nothing.
    s.width = vx_dimension{0, VX_UNIT_AUTO};
    s.min_width = pt(0);
    set(label, s);
    compute(t.root(), 100, 100);
    CHECK_FRAME(label, 0, 0, 0, 100);
}

void test_flex_text_wraps_in_column() {
    Tree t;
    vx_layout_style s = style();
    s.direction = VX_FLEX_COLUMN;
    s.padding = vx_edges{10, 10, 10, 10};
    set(t.root(), s);
    FakeText text{6}; // 350 wide on one line
    vx_layout_node *label = add(t.root(), style());
    vx_layout_node_set_measure(label, measure_text, &text);
    compute(t.root(), 200, 300);
    // Stretched to 180; 3 words per line (170) -> 2 lines.
    CHECK_FRAME(label, 10, 10, 180, 40);
}

void test_fit_content_root() {
    Tree t;
    vx_layout_style s = style();
    s.padding = vx_edges{2, 3, 4, 5};
    s.column_gap = 6;
    set(t.root(), s);
    box(t.root(), 10, 10);
    box(t.root(), 20, 30);
    compute(t.root(), INFINITY, INFINITY);
    CHECK_FRAME(t.root(), 0, 0, 2 + 10 + 6 + 20 + 4, 3 + 30 + 5);
}

void test_percentages_and_aspect_ratio() {
    Tree t;
    vx_layout_style s = style();
    s.width = pct(50);
    s.height = pct(25);
    vx_layout_node *a = add(t.root(), s);
    s = style();
    s.width = pt(40);
    s.aspect_ratio = 2.0f;
    s.align_self = VX_ALIGN_START;
    vx_layout_node *b = add(t.root(), s);
    compute(t.root(), 400, 200);
    CHECK_FRAME(a, 0, 0, 200, 50);
    CHECK_FRAME(b, 200, 0, 40, 20);
}

void test_display_none_and_absolute() {
    Tree t;
    vx_layout_style s = style();
    s.padding = vx_edges{10, 10, 10, 10};
    s.border = vx_edges{1, 1, 1, 1};
    set(t.root(), s);
    vx_layout_node *hidden = box(t.root(), 50, 50);
    vx_layout_node *inner = box(hidden, 5, 5);
    vx_layout_node *a = box(t.root(), 30, 30);
    s = style();
    s.display = VX_DISPLAY_NONE;
    s.width = pt(50);
    set(hidden, s);

    s = style();
    s.position = VX_POSITION_ABSOLUTE;
    s.inset_right = pt(5);
    s.inset_bottom = pt(5);
    s.width = pt(20);
    s.height = pt(10);
    vx_layout_node *abs = add(t.root(), s);
    s = style();
    s.position = VX_POSITION_ABSOLUTE;
    s.inset_left = pt(0);
    s.inset_right = pt(0);
    s.inset_top = pct(50);
    s.height = pt(4);
    vx_layout_node *bar = add(t.root(), s);
    compute(t.root(), 200, 100);
    CHECK_FRAME(hidden, 0, 0, 0, 0);
    CHECK_FRAME(inner, 0, 0, 0, 0);
    CHECK_FRAME(a, 11, 11, 30, 30); // absolute siblings don't take space
    CHECK_FRAME(abs, 200 - 1 - 5 - 20, 100 - 1 - 5 - 10, 20, 10);
    CHECK_FRAME(bar, 1, 1 + 49, 198, 4); // insets resolve against the padding box
}

void test_nested_flex_and_incremental() {
    Tree t;
    vx_layout_style s = style();
    s.direction = VX_FLEX_COLUMN;
    set(t.root(), s);
    s = style();
    s.flex_grow = 1.0f;
    vx_layout_node *row = add(t.root(), s);
    s = style();
    s.flex_grow = 1.0f;
    std::vector<vx_layout_node *> cells;
    for (int i = 0; i < 4; ++i) {
        cells.push_back(add(row, s));
    }
    vx_layout_node *footer = box(t.root(), 10, 20);
    compute(t.root(), 400, 300);
    CHECK_FRAME(row, 0, 0, 400, 280);
    CHECK_FRAME(cells[3], 300, 0, 100, 280);
    CHECK_FRAME(footer, 0, 280, 10, 20);

    // Unchanged: nothing re-solved.
    uint32_t measures = 0;
    uint32_t solves = 0;
    compute(t.root(), 400, 300);
    VX_CHECK_EQ(vx_layout_get_last_stats(t.root(), &measures, &solves), VX_OK);
    VX_CHECK_EQ(solves, 0U);

    // A leaf change re-solves the path to it, and gives the same answer as a fresh tree.
    vx_layout_style fs = style();
    fs.width = pt(10);
    fs.height = pt(60);
    set(footer, fs);
    compute(t.root(), 400, 300);
    vx_layout_get_last_stats(t.root(), &measures, &solves);
    VX_CHECK(solves > 0U);
    CHECK_FRAME(row, 0, 0, 400, 240);
    CHECK_FRAME(cells[0], 0, 0, 100, 240);
    CHECK_FRAME(footer, 0, 240, 10, 60);
}

void test_measure_cache() {
    Tree t;
    struct Counter {
        int calls;
    } counter{0};
    vx_layout_node *label = add(t.root(), style());
    vx_layout_node_set_measure(
        label,
        [](vx_layout_node *node, vx_size, void *) {
            auto *c = static_cast<Counter *>(vx_layout_node_get_measure_userdata(node));
            ++c->calls;
            return vx_size{170.0f, 20.0f};
        },
        &counter);
    compute(t.root(), 300, 100);
    const int first = counter.calls;
    VX_CHECK(first >= 1 && first <= 4);
    compute(t.root(), 300, 100);
    VX_CHECK_EQ(counter.calls, first); // clean tree: no measuring at all
    vx_layout_node_mark_dirty(label);
    compute(t.root(), 300, 100);
    VX_CHECK(counter.calls > first);
}

// ---- grid ---------------------------------------------------------------------------

vx_grid_track track(float v, uint32_t unit) {
    const vx_track_size max{v, unit};
    const vx_track_size min =
        unit == VX_TRACK_FR ? vx_track_size{0.0f, VX_TRACK_AUTO} : max; // "1fr" = minmax(auto, 1fr)
    return vx_grid_track{min, max};
}

void test_grid_fixed_and_fr() {
    Tree t;
    vx_layout_style s = style();
    s.display = VX_DISPLAY_GRID;
    s.column_gap = 10;
    s.row_gap = 10;
    set(t.root(), s);
    const vx_grid_track cols[] = {track(100, VX_TRACK_POINTS), track(1, VX_TRACK_FR),
                                  track(2, VX_TRACK_FR)};
    const vx_grid_track rows[] = {track(50, VX_TRACK_POINTS)};
    vx_layout_node_set_grid_template(t.root(), VX_GRID_COLUMNS, cols, 3);
    vx_layout_node_set_grid_template(t.root(), VX_GRID_ROWS, rows, 1);
    std::vector<vx_layout_node *> items;
    for (int i = 0; i < 5; ++i) {
        items.push_back(add(t.root(), style()));
    }
    compute(t.root(), 400, 300);
    // fr space: 400 - 100 - 20 = 280 -> 93.33 / 186.67
    CHECK_FRAME(items[0], 0, 0, 100, 50);
    CHECK_FRAME(items[1], 110, 0, 93.333f, 50);
    CHECK_FRAME(items[2], 213.333f, 0, 186.667f, 50);
    // Implicit row (auto) holds the rest: auto rows stretch to fill the height.
    CHECK_FRAME(items[3], 0, 60, 100, 240);
}

void test_grid_placement_and_spans() {
    Tree t;
    vx_layout_style s = style();
    s.display = VX_DISPLAY_GRID;
    set(t.root(), s);
    const vx_grid_track cols[] = {track(50, VX_TRACK_POINTS), track(50, VX_TRACK_POINTS),
                                  track(50, VX_TRACK_POINTS)};
    vx_layout_node_set_grid_template(t.root(), VX_GRID_COLUMNS, cols, 3);
    s = style();
    s.grid_auto_rows = track(20, VX_TRACK_POINTS);
    s.display = VX_DISPLAY_GRID;
    set(t.root(), s);

    vx_layout_style is = style();
    is.grid_column_start = 2;
    is.grid_column_span = 2;
    is.grid_row_start = 1;
    vx_layout_node *wide = add(t.root(), is); // row 1, cols 2-3
    vx_layout_node *a = add(t.root(), style()); // auto -> row 1 col 1
    vx_layout_node *b = add(t.root(), style()); // auto -> row 2 col 1
    is = style();
    is.grid_column_start = -1; // last line -> clamps into the last column
    is.grid_column_span = 1;
    is.grid_column_start = -2; // line before the last: column 3
    vx_layout_node *c = add(t.root(), is);
    compute(t.root(), INFINITY, INFINITY);
    CHECK_FRAME(t.root(), 0, 0, 150, 40);
    CHECK_FRAME(wide, 50, 0, 100, 20);
    CHECK_FRAME(a, 0, 0, 50, 20);
    CHECK_FRAME(b, 0, 20, 50, 20);
    CHECK_FRAME(c, 100, 20, 50, 20);

    // Column flow.
    s.grid_auto_flow = VX_GRID_FLOW_COLUMN;
    set(t.root(), s);
    const vx_grid_track rows[] = {track(20, VX_TRACK_POINTS), track(20, VX_TRACK_POINTS)};
    vx_layout_node_set_grid_template(t.root(), VX_GRID_ROWS, rows, 2);
    set(wide, style());
    set(c, style());
    compute(t.root(), INFINITY, INFINITY);
    CHECK_FRAME(wide, 0, 0, 50, 20);
    CHECK_FRAME(a, 0, 20, 50, 20);
    CHECK_FRAME(b, 50, 0, 50, 20);
    CHECK_FRAME(c, 50, 20, 50, 20);
}

void test_grid_intrinsic_tracks() {
    Tree t;
    vx_layout_style s = style();
    s.display = VX_DISPLAY_GRID;
    s.justify_content = VX_ALIGN_START;
    set(t.root(), s);
    const vx_grid_track cols[] = {
        vx_grid_track{vx_track_size{0, VX_TRACK_AUTO}, vx_track_size{0, VX_TRACK_MAX_CONTENT}},
        vx_grid_track{vx_track_size{0, VX_TRACK_MIN_CONTENT}, vx_track_size{0, VX_TRACK_MIN_CONTENT}},
        track(1, VX_TRACK_FR)};
    vx_layout_node_set_grid_template(t.root(), VX_GRID_COLUMNS, cols, 3);
    FakeText t1{2}; // max 110, min 50
    FakeText t2{3}; // max 170, min 50
    vx_layout_node *l1 = add(t.root(), style());
    vx_layout_node_set_measure(l1, measure_text, &t1);
    vx_layout_node *l2 = add(t.root(), style());
    vx_layout_node_set_measure(l2, measure_text, &t2);
    vx_layout_node *rest = add(t.root(), style());
    compute(t.root(), 400, 100);
    CHECK_FRAME(l1, 0, 0, 110, 100);
    CHECK_FRAME(l2, 110, 0, 50, 100); // min-content column: one word per line
    CHECK_FRAME(rest, 160, 0, 240, 100);
}

void test_grid_alignment() {
    Tree t;
    vx_layout_style s = style();
    s.display = VX_DISPLAY_GRID;
    s.justify_items = VX_ALIGN_CENTER;
    s.align_items = VX_ALIGN_END;
    set(t.root(), s);
    const vx_grid_track cols[] = {track(100, VX_TRACK_POINTS)};
    const vx_grid_track rows[] = {track(100, VX_TRACK_POINTS)};
    vx_layout_node_set_grid_template(t.root(), VX_GRID_COLUMNS, cols, 1);
    vx_layout_node_set_grid_template(t.root(), VX_GRID_ROWS, rows, 1);
    vx_layout_node *a = box(t.root(), 20, 10);
    compute(t.root(), 300, 300);
    CHECK_FRAME(a, 40, 90, 20, 10);

    s.justify_content = VX_ALIGN_CENTER;
    s.align_content = VX_ALIGN_END;
    set(t.root(), s);
    compute(t.root(), 300, 300);
    CHECK_FRAME(a, 140, 290, 20, 10);
}

void test_degenerate_inputs() {
    Tree t;
    vx_layout_style s = style();
    s.padding = vx_edges{1e9f, 1e9f, 1e9f, 1e9f};
    s.wrap = VX_FLEX_WRAP;
    set(t.root(), s);
    vx_layout_style c = style();
    c.flex_grow = 1e30f;
    c.width = pt(-50);
    c.margin = vx_edges{-1e9f, 0, 1e9f, 0};
    for (int i = 0; i < 20; ++i) {
        add(t.root(), c);
    }
    compute(t.root(), 0, 0);
    compute(t.root(), 1e30f, INFINITY);
    for (size_t i = 0; i < vx_layout_node_child_count(t.root()); ++i) {
        const vx_rect r = frame(vx_layout_node_child_at(t.root(), i));
        VX_CHECK(std::isfinite(r.x) && std::isfinite(r.y) && r.width >= 0 && r.height >= 0);
    }

    Tree g;
    s = style();
    s.display = VX_DISPLAY_GRID;
    set(g.root(), s);
    c = style();
    c.grid_column_start = 10000;
    c.grid_column_span = 10000;
    c.grid_row_start = -10000;
    c.grid_row_span = 10000;
    add(g.root(), c);
    compute(g.root(), 100, 100);
    VX_CHECK(std::isfinite(frame(vx_layout_node_child_at(g.root(), 0)).x));
}

} // namespace

int main() {
    test_tree_ownership();
    test_style_and_dirty();
    test_flex_row_basics();
    test_flex_grow_shrink();
    test_flex_min_max_freeze();
    test_flex_fractional_grow_sum();
    test_flex_justify_content();
    test_flex_column_and_reverse();
    test_flex_wrap_and_align_content();
    test_flex_auto_margins();
    test_flex_min_content_auto_minimum();
    test_flex_text_wraps_in_column();
    test_fit_content_root();
    test_percentages_and_aspect_ratio();
    test_display_none_and_absolute();
    test_nested_flex_and_incremental();
    test_measure_cache();
    test_grid_fixed_and_fr();
    test_grid_placement_and_spans();
    test_grid_intrinsic_tracks();
    test_grid_alignment();
    test_degenerate_inputs();
    VX_TEST_MAIN_END();
}
