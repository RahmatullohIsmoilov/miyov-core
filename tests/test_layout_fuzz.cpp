// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Layout fuzz test. Builds random flex/grid trees from a byte stream and
// checks invariants that must hold for ANY input:
//   - mv_layout_compute succeeds and terminates;
//   - every frame is finite with non-negative size;
//   - solving is deterministic (two identical trees give identical frames);
//   - incremental relayout after random style edits equals a fresh solve;
//   - nothing leaks or reads out of bounds (run under ASan/UBSan in CI).
//
// Two entry points share the generator:
//   - default build: a ctest that runs MIYOV_LAYOUT_FUZZ_ITERATIONS seeds
//     (default 2000) from a fixed PRNG, so failures reproduce exactly;
//   - -DMIYOV_LIBFUZZER=ON with clang: LLVMFuzzerTestOneInput for
//     coverage-guided fuzzing (see tests/CMakeLists.txt).

#include <miyov/layout.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

// Environment variable or "" (MSVC rejects std::getenv as unsafe).
std::string test_env(const char *name) {
#if defined(_MSC_VER)
    char *value = nullptr;
    size_t length = 0;
    std::string result;
    if (_dupenv_s(&value, &length, name) == 0 && value != nullptr) {
        result = value;
    }
    std::free(value);
    return result;
#else
    const char *value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

class Bytes {
  public:
    Bytes(const uint8_t *data, size_t size) : data_(data), size_(size) {}
    uint8_t u8() { return pos_ < size_ ? data_[pos_++] : 0U; }
    uint32_t pick(uint32_t n) { return n == 0 ? 0 : u8() % n; }
    bool chance(uint32_t percent) { return pick(100) < percent; }
    float length() {
        switch (pick(8)) {
        case 0:
            return 0.0f;
        case 1:
            return static_cast<float>(u8()) * 0.25f;
        case 2:
            return static_cast<float>(u8()) * 4.0f;
        case 3:
            return 1.0e4f * static_cast<float>(u8()); // up to 2.55e6, inside kMaxCoordinate
        default:
            return static_cast<float>(u8());
        }
    }
    mv_dimension dimension() {
        switch (pick(6)) {
        case 0:
        case 1:
        case 2:
            return mv_dimension{0.0f, MV_UNIT_AUTO};
        case 3:
            return mv_dimension{static_cast<float>(pick(201)), MV_UNIT_PERCENT};
        default:
            return mv_dimension{length(), MV_UNIT_POINTS};
        }
    }
    mv_edges edges(bool allow_negative) {
        mv_edges e{};
        if (chance(60)) {
            return e;
        }
        float *v[4] = {&e.left, &e.top, &e.right, &e.bottom};
        for (float *f : v) {
            *f = static_cast<float>(pick(32));
            if (allow_negative && chance(15)) {
                *f = -*f;
            }
        }
        return e;
    }
    mv_track_size track_size(bool is_max) {
        const uint32_t unit = pick(6);
        float v = static_cast<float>(pick(200));
        if (unit == MV_TRACK_FR) {
            v = static_cast<float>(pick(5)) * 0.5f;
            if (!is_max) {
                return mv_track_size{0.0f, MV_TRACK_AUTO};
            }
        }
        if (unit == MV_TRACK_PERCENT) {
            v = static_cast<float>(pick(101));
        }
        return mv_track_size{v, unit};
    }
    mv_grid_track track() { return mv_grid_track{track_size(false), track_size(true)}; }

  private:
    const uint8_t *data_;
    size_t size_;
    size_t pos_ = 0;
};

// Text-like leaf: width w on one line, wraps to fit narrower widths.
struct Leaf {
    float w;
    float line_h;
};

mv_size measure_leaf(mv_layout_node *node, mv_size avail, void *) {
    const auto *leaf = static_cast<const Leaf *>(mv_layout_node_get_measure_userdata(node));
    if (!(avail.width >= 0.0f)) {
        std::fprintf(stderr, "measure got invalid width\n");
        std::abort();
    }
    if (avail.width >= leaf->w) {
        return mv_size{leaf->w, leaf->line_h};
    }
    const float word = std::fmin(leaf->w, 30.0f);
    const float width = std::fmax(avail.width, word);
    const float lines = std::ceil(leaf->w / width);
    return mv_size{width, lines * leaf->line_h};
}

mv_layout_style random_style(Bytes &b, bool is_root) {
    mv_layout_style s;
    mv_layout_style_init(&s, sizeof(s));
    s.display = b.pick(10) < 6 ? MV_DISPLAY_FLEX : (b.chance(80) ? MV_DISPLAY_GRID : MV_DISPLAY_NONE);
    if (is_root && s.display == MV_DISPLAY_NONE) {
        s.display = MV_DISPLAY_FLEX;
    }
    s.position = !is_root && b.chance(10) ? MV_POSITION_ABSOLUTE : MV_POSITION_RELATIVE;
    s.direction = b.pick(4);
    s.wrap = b.pick(3);
    s.justify_content = b.pick(8);
    s.align_items = b.pick(5);
    s.align_self = b.pick(5);
    s.align_content = b.pick(8);
    s.justify_items = b.pick(5);
    s.justify_self = b.pick(5);
    s.width = b.dimension();
    s.height = b.dimension();
    if (b.chance(20)) {
        s.min_width = b.dimension();
        s.min_height = b.dimension();
    }
    if (b.chance(20)) {
        s.max_width = b.dimension();
        s.max_height = b.dimension();
    }
    if (b.chance(10)) {
        s.aspect_ratio = 0.25f + static_cast<float>(b.pick(16)) * 0.25f;
    }
    s.flex_grow = b.chance(40) ? static_cast<float>(b.pick(5)) * 0.5f : 0.0f;
    s.flex_shrink = b.chance(20) ? static_cast<float>(b.pick(4)) : 1.0f;
    if (b.chance(25)) {
        s.flex_basis = b.dimension();
    }
    s.row_gap = b.chance(30) ? static_cast<float>(b.pick(20)) : 0.0f;
    s.column_gap = b.chance(30) ? static_cast<float>(b.pick(20)) : 0.0f;
    s.padding = b.edges(false);
    s.border = b.edges(false);
    s.margin = b.edges(true);
    s.margin_auto = b.chance(15) ? b.pick(16) : 0U;
    if (s.position == MV_POSITION_ABSOLUTE) {
        s.inset_left = b.dimension();
        s.inset_top = b.dimension();
        s.inset_right = b.dimension();
        s.inset_bottom = b.dimension();
    }
    if (b.chance(40)) {
        s.grid_column_start = static_cast<int32_t>(b.pick(9)) - 4;
        s.grid_column_span = 1U + b.pick(3);
    }
    if (b.chance(40)) {
        s.grid_row_start = static_cast<int32_t>(b.pick(9)) - 4;
        s.grid_row_span = 1U + b.pick(3);
    }
    if (b.chance(2)) {
        s.grid_column_start = b.chance(50) ? 10000 : -10000;
        s.grid_column_span = 1U + b.pick(1000);
    }
    s.grid_auto_flow = b.pick(2);
    s.grid_auto_columns = b.track();
    s.grid_auto_rows = b.track();
    return s;
}

// A flat description of a tree, so it can be built twice identically.
struct NodeSpec {
    int parent;
    mv_layout_style style;
    std::vector<mv_grid_track> cols;
    std::vector<mv_grid_track> rows;
    bool has_measure;
    Leaf leaf;
};

std::vector<NodeSpec> random_tree(Bytes &b) {
    std::vector<NodeSpec> specs;
    const size_t count = 1U + b.pick(40);
    for (size_t i = 0; i < count; ++i) {
        NodeSpec spec{};
        spec.parent = i == 0 ? -1 : static_cast<int>(b.pick(static_cast<uint32_t>(i)));
        spec.style = random_style(b, i == 0);
        const uint32_t ncols = b.pick(5);
        const uint32_t nrows = b.pick(4);
        for (uint32_t k = 0; k < ncols; ++k) {
            spec.cols.push_back(b.track());
        }
        for (uint32_t k = 0; k < nrows; ++k) {
            spec.rows.push_back(b.track());
        }
        spec.has_measure = b.chance(40);
        spec.leaf = Leaf{static_cast<float>(b.pick(300)), 10.0f + static_cast<float>(b.pick(20))};
        specs.push_back(spec);
    }
    return specs;
}

class Built {
  public:
    explicit Built(std::vector<NodeSpec> &specs) {
        for (auto &spec : specs) {
            mv_layout_node *n = nullptr;
            if (mv_layout_node_create(&n) != MV_OK) {
                std::abort();
            }
            apply(n, spec);
            if (spec.parent >= 0) {
                mv_layout_node_append_child(nodes_[static_cast<size_t>(spec.parent)], n);
            }
            nodes_.push_back(n);
        }
    }
    ~Built() { mv_layout_node_destroy(nodes_.front()); }
    Built(const Built &) = delete;
    Built &operator=(const Built &) = delete;

    static void apply(mv_layout_node *n, NodeSpec &spec) {
        if (mv_layout_node_set_style(n, &spec.style) != MV_OK) {
            std::fprintf(stderr, "generated style rejected\n");
            std::abort();
        }
        mv_layout_node_set_grid_template(n, MV_GRID_COLUMNS, spec.cols.data(), spec.cols.size());
        mv_layout_node_set_grid_template(n, MV_GRID_ROWS, spec.rows.data(), spec.rows.size());
        mv_layout_node_set_measure(n, spec.has_measure ? measure_leaf : nullptr, &spec.leaf);
    }
    mv_layout_node *root() const { return nodes_.front(); }
    mv_layout_node *at(size_t i) const { return nodes_[i]; }
    size_t size() const { return nodes_.size(); }

  private:
    std::vector<mv_layout_node *> nodes_;
};

struct Edit {
    size_t index;
    bool restyle;
    mv_layout_style style;
    float leaf_w;
};

struct Case {
    std::vector<NodeSpec> specs;
    mv_size avail;
    std::vector<Edit> edits;
    mv_size avail2;
};

struct Failure {
    const char *what = nullptr;
    size_t node = 0;
    mv_rect a{};
    mv_rect b{};
};

bool bad_frame(const mv_rect &r) {
    return !std::isfinite(r.x) || !std::isfinite(r.y) || !std::isfinite(r.width) ||
           !std::isfinite(r.height) || r.width < 0.0f || r.height < 0.0f;
}

bool equal(float a, float b) { return std::fabs(a - b) <= 1e-3f * std::fmax(1.0f, std::fabs(a)); }

bool check_finite(const Built &t, Failure &f) {
    for (size_t i = 0; i < t.size(); ++i) {
        mv_rect r{};
        mv_layout_node_get_frame(t.at(i), &r);
        if (bad_frame(r)) {
            f = Failure{"non-finite or negative frame", i, r, r};
            return false;
        }
    }
    return true;
}

bool check_same(const Built &a, const Built &b, const char *what, Failure &f) {
    for (size_t i = 0; i < a.size(); ++i) {
        mv_rect ra{};
        mv_rect rb{};
        mv_layout_node_get_frame(a.at(i), &ra);
        mv_layout_node_get_frame(b.at(i), &rb);
        if (!equal(ra.x, rb.x) || !equal(ra.y, rb.y) || !equal(ra.width, rb.width) ||
            !equal(ra.height, rb.height)) {
            f = Failure{what, i, ra, rb};
            return false;
        }
    }
    return true;
}

bool compute(const Built &t, mv_size avail, Failure &f) {
    if (mv_layout_compute(t.root(), avail) != MV_OK) {
        f = Failure{"mv_layout_compute failed", 0, {}, {}};
        return false;
    }
    return true;
}

mv_size random_avail(Bytes &b) {
    auto axis = [&]() {
        switch (b.pick(5)) {
        case 0:
            return INFINITY;
        case 1:
            return 0.0f;
        default:
            return static_cast<float>(b.pick(1200));
        }
    };
    const float w = axis();
    return mv_size{w, axis()};
}

Case make_case(const uint8_t *data, size_t size) {
    Bytes b(data, size);
    Case c;
    c.specs = random_tree(b);
    c.avail = random_avail(b);
    const uint32_t edits = 1U + b.pick(3);
    for (uint32_t e = 0; e < edits; ++e) {
        Edit ed{};
        ed.index = b.pick(static_cast<uint32_t>(c.specs.size()));
        ed.restyle = b.chance(50);
        if (ed.restyle) {
            ed.style = random_style(b, ed.index == 0);
        } else {
            ed.leaf_w = static_cast<float>(b.pick(300));
        }
        c.edits.push_back(ed);
    }
    c.avail2 = b.chance(50) ? c.avail : random_avail(b);
    return c;
}

// Returns false and fills `f` on the first violated invariant.
bool run_case(const Case &input, Failure &f) {
    std::vector<NodeSpec> specs = input.specs;
    Built t1(specs);
    if (!compute(t1, input.avail, f) || !check_finite(t1, f)) {
        return false;
    }
    {
        std::vector<NodeSpec> specs2 = input.specs;
        Built t2(specs2);
        if (!compute(t2, input.avail, f) || !check_same(t1, t2, "nondeterministic layout", f)) {
            return false;
        }
    }
    // Incremental: edit a few nodes, recompute, compare against a fresh tree.
    for (const Edit &ed : input.edits) {
        if (ed.restyle) {
            specs[ed.index].style = ed.style;
        } else {
            specs[ed.index].leaf.w = ed.leaf_w;
            mv_layout_node_mark_dirty(t1.at(ed.index));
        }
        Built::apply(t1.at(ed.index), specs[ed.index]);
    }
    if (!compute(t1, input.avail2, f) || !check_finite(t1, f)) {
        return false;
    }
    std::vector<NodeSpec> specs3 = specs;
    Built fresh(specs3);
    return compute(fresh, input.avail2, f) &&
           check_same(t1, fresh, "incremental layout differs from a fresh solve", f);
}

// ---- test-case reduction (MIYOV_LAYOUT_FUZZ_REDUCE=1) ----------------------------------

Case remove_subtree(const Case &c, size_t root) {
    std::vector<bool> gone(c.specs.size(), false);
    gone[root] = true;
    for (size_t i = root + 1; i < c.specs.size(); ++i) {
        const int p = c.specs[i].parent;
        gone[i] = p >= 0 && gone[static_cast<size_t>(p)];
    }
    std::vector<int> map(c.specs.size(), -1);
    Case out;
    out.avail = c.avail;
    out.avail2 = c.avail2;
    for (size_t i = 0; i < c.specs.size(); ++i) {
        if (!gone[i]) {
            map[i] = static_cast<int>(out.specs.size());
            NodeSpec n = c.specs[i];
            n.parent = n.parent >= 0 ? map[static_cast<size_t>(n.parent)] : -1;
            out.specs.push_back(n);
        }
    }
    for (const Edit &e : c.edits) {
        if (!gone[e.index]) {
            Edit ne = e;
            ne.index = static_cast<size_t>(map[e.index]);
            out.edits.push_back(ne);
        }
    }
    return out;
}

using StyleFix = void (*)(mv_layout_style &);

const StyleFix kStyleFixes[] = {
    [](mv_layout_style &s) { s.display = MV_DISPLAY_FLEX; },
    [](mv_layout_style &s) { s.position = MV_POSITION_RELATIVE; },
    [](mv_layout_style &s) { s.direction = MV_FLEX_ROW; },
    [](mv_layout_style &s) { s.wrap = MV_FLEX_NOWRAP; },
    [](mv_layout_style &s) { s.justify_content = MV_ALIGN_AUTO; },
    [](mv_layout_style &s) { s.align_items = MV_ALIGN_AUTO; },
    [](mv_layout_style &s) { s.align_self = MV_ALIGN_AUTO; },
    [](mv_layout_style &s) { s.align_content = MV_ALIGN_AUTO; },
    [](mv_layout_style &s) { s.justify_items = MV_ALIGN_AUTO; },
    [](mv_layout_style &s) { s.justify_self = MV_ALIGN_AUTO; },
    [](mv_layout_style &s) { s.width = mv_dimension{0, MV_UNIT_AUTO}; },
    [](mv_layout_style &s) { s.height = mv_dimension{0, MV_UNIT_AUTO}; },
    [](mv_layout_style &s) { s.min_width = mv_dimension{0, MV_UNIT_AUTO}; },
    [](mv_layout_style &s) { s.min_height = mv_dimension{0, MV_UNIT_AUTO}; },
    [](mv_layout_style &s) { s.max_width = mv_dimension{0, MV_UNIT_AUTO}; },
    [](mv_layout_style &s) { s.max_height = mv_dimension{0, MV_UNIT_AUTO}; },
    [](mv_layout_style &s) { s.aspect_ratio = 0.0f; },
    [](mv_layout_style &s) { s.flex_grow = 0.0f; },
    [](mv_layout_style &s) { s.flex_shrink = 1.0f; },
    [](mv_layout_style &s) { s.flex_basis = mv_dimension{0, MV_UNIT_AUTO}; },
    [](mv_layout_style &s) { s.row_gap = 0.0f; },
    [](mv_layout_style &s) { s.column_gap = 0.0f; },
    [](mv_layout_style &s) { s.padding = mv_edges{}; },
    [](mv_layout_style &s) { s.border = mv_edges{}; },
    [](mv_layout_style &s) { s.margin = mv_edges{}; },
    [](mv_layout_style &s) { s.margin_auto = 0U; },
    [](mv_layout_style &s) {
        s.inset_left = s.inset_top = s.inset_right = s.inset_bottom = mv_dimension{0, MV_UNIT_AUTO};
    },
    [](mv_layout_style &s) {
        s.grid_column_start = 0;
        s.grid_column_span = 1;
    },
    [](mv_layout_style &s) {
        s.grid_row_start = 0;
        s.grid_row_span = 1;
    },
    [](mv_layout_style &s) { s.grid_auto_flow = MV_GRID_FLOW_ROW; },
    [](mv_layout_style &s) { s.grid_auto_columns = mv_grid_track{}; },
    [](mv_layout_style &s) { s.grid_auto_rows = mv_grid_track{}; },
};

bool still_fails(const Case &c) {
    Failure f;
    return !run_case(c, f);
}

Case reduce(Case c) {
    bool progress = true;
    while (progress) {
        progress = false;
        for (size_t i = c.specs.size(); i-- > 1;) {
            if (i < c.specs.size()) {
                Case t = remove_subtree(c, i);
                if (still_fails(t)) {
                    c = t;
                    progress = true;
                }
            }
        }
        for (size_t e = c.edits.size(); e-- > 0;) {
            Case t = c;
            t.edits.erase(t.edits.begin() + static_cast<std::ptrdiff_t>(e));
            if (still_fails(t)) {
                c = t;
                progress = true;
            }
        }
        for (size_t i = 0; i < c.specs.size(); ++i) {
            for (StyleFix fix : kStyleFixes) {
                Case t = c;
                fix(t.specs[i].style);
                if (std::memcmp(&t.specs[i].style, &c.specs[i].style, sizeof(mv_layout_style)) != 0 &&
                    still_fails(t)) {
                    c = t;
                    progress = true;
                }
            }
            Case t = c;
            t.specs[i].cols.clear();
            t.specs[i].rows.clear();
            if ((!c.specs[i].cols.empty() || !c.specs[i].rows.empty()) && still_fails(t)) {
                c = t;
                progress = true;
            }
            t = c;
            t.specs[i].has_measure = false;
            if (c.specs[i].has_measure && still_fails(t)) {
                c = t;
                progress = true;
            }
        }
        for (size_t e = 0; e < c.edits.size(); ++e) {
            if (!c.edits[e].restyle) {
                continue;
            }
            for (StyleFix fix : kStyleFixes) {
                Case t = c;
                fix(t.edits[e].style);
                if (std::memcmp(&t.edits[e].style, &c.edits[e].style, sizeof(mv_layout_style)) != 0 &&
                    still_fails(t)) {
                    c = t;
                    progress = true;
                }
            }
        }
    }
    return c;
}

void dump_style(const char *label, const mv_layout_style &s) {
    mv_layout_style d;
    mv_layout_style_init(&d, sizeof(d));
    std::fprintf(stderr, "  %s:", label);
    auto u = [&](const char *name, uint32_t v, uint32_t def) {
        if (v != def) {
            std::fprintf(stderr, " %s=%u", name, v);
        }
    };
    auto i32 = [&](const char *name, int32_t v, int32_t def) {
        if (v != def) {
            std::fprintf(stderr, " %s=%d", name, v);
        }
    };
    auto fl = [&](const char *name, float v, float def) {
        if (v != def) {
            std::fprintf(stderr, " %s=%g", name, static_cast<double>(v));
        }
    };
    auto dim = [&](const char *name, const mv_dimension &v) {
        if (v.unit != MV_UNIT_AUTO) {
            std::fprintf(stderr, " %s=%g%s", name, static_cast<double>(v.value),
                         v.unit == MV_UNIT_PERCENT ? "%" : "px");
        }
    };
    auto edges = [&](const char *name, const mv_edges &e) {
        if (e.left != 0.0f || e.top != 0.0f || e.right != 0.0f || e.bottom != 0.0f) {
            std::fprintf(stderr, " %s=(l%g t%g r%g b%g)", name, static_cast<double>(e.left),
                         static_cast<double>(e.top), static_cast<double>(e.right),
                         static_cast<double>(e.bottom));
        }
    };
    auto track = [&](const char *name, const mv_grid_track &t) {
        if (t.min.unit != 0U || t.max.unit != 0U) {
            std::fprintf(stderr, " %s=minmax(%g/%u,%g/%u)", name, static_cast<double>(t.min.value),
                         t.min.unit, static_cast<double>(t.max.value), t.max.unit);
        }
    };
    u("display", s.display, d.display);
    u("position", s.position, d.position);
    u("direction", s.direction, d.direction);
    u("wrap", s.wrap, d.wrap);
    u("justify_content", s.justify_content, d.justify_content);
    u("align_items", s.align_items, d.align_items);
    u("align_self", s.align_self, d.align_self);
    u("align_content", s.align_content, d.align_content);
    u("justify_items", s.justify_items, d.justify_items);
    u("justify_self", s.justify_self, d.justify_self);
    dim("width", s.width);
    dim("height", s.height);
    dim("min_width", s.min_width);
    dim("min_height", s.min_height);
    dim("max_width", s.max_width);
    dim("max_height", s.max_height);
    fl("aspect_ratio", s.aspect_ratio, d.aspect_ratio);
    fl("grow", s.flex_grow, d.flex_grow);
    fl("shrink", s.flex_shrink, d.flex_shrink);
    dim("basis", s.flex_basis);
    fl("row_gap", s.row_gap, 0.0f);
    fl("column_gap", s.column_gap, 0.0f);
    edges("padding", s.padding);
    edges("border", s.border);
    edges("margin", s.margin);
    u("margin_auto", s.margin_auto, 0U);
    dim("left", s.inset_left);
    dim("top", s.inset_top);
    dim("right", s.inset_right);
    dim("bottom", s.inset_bottom);
    i32("col", s.grid_column_start, d.grid_column_start);
    u("col_span", s.grid_column_span, d.grid_column_span);
    i32("row", s.grid_row_start, d.grid_row_start);
    u("row_span", s.grid_row_span, d.grid_row_span);
    u("flow", s.grid_auto_flow, d.grid_auto_flow);
    track("auto_cols", s.grid_auto_columns);
    track("auto_rows", s.grid_auto_rows);
    std::fprintf(stderr, "\n");
}

void dump_case(const Case &c) {
    std::fprintf(stderr, "avail=(%g, %g) avail2=(%g, %g)\n", static_cast<double>(c.avail.width),
                 static_cast<double>(c.avail.height), static_cast<double>(c.avail2.width),
                 static_cast<double>(c.avail2.height));
    for (size_t i = 0; i < c.specs.size(); ++i) {
        const NodeSpec &n = c.specs[i];
        std::fprintf(stderr, "node %zu parent=%d", i, n.parent);
        if (n.has_measure) {
            std::fprintf(stderr, " measure(w=%g line=%g)", static_cast<double>(n.leaf.w),
                         static_cast<double>(n.leaf.line_h));
        }
        for (const auto &t : n.cols) {
            std::fprintf(stderr, " col=minmax(%g/%u,%g/%u)", static_cast<double>(t.min.value),
                         t.min.unit, static_cast<double>(t.max.value), t.max.unit);
        }
        for (const auto &t : n.rows) {
            std::fprintf(stderr, " row=minmax(%g/%u,%g/%u)", static_cast<double>(t.min.value),
                         t.min.unit, static_cast<double>(t.max.value), t.max.unit);
        }
        std::fprintf(stderr, "\n");
        dump_style("style", n.style);
    }
    for (const Edit &e : c.edits) {
        if (e.restyle) {
            std::fprintf(stderr, "edit node %zu restyle\n", e.index);
            dump_style("new style", e.style);
        } else {
            std::fprintf(stderr, "edit node %zu leaf w=%g\n", e.index, static_cast<double>(e.leaf_w));
        }
    }
}

void run_one(const uint8_t *data, size_t size) {
    const Case c = make_case(data, size);
    Failure f;
    if (run_case(c, f)) {
        return;
    }
    std::fprintf(stderr, "layout fuzz: %s at node %zu: (%g %g %g %g) vs (%g %g %g %g)\n", f.what,
                 f.node, static_cast<double>(f.a.x), static_cast<double>(f.a.y),
                 static_cast<double>(f.a.width), static_cast<double>(f.a.height),
                 static_cast<double>(f.b.x), static_cast<double>(f.b.y),
                 static_cast<double>(f.b.width), static_cast<double>(f.b.height));
    if (!test_env("MIYOV_LAYOUT_FUZZ_REDUCE").empty()) {
        const Case r = reduce(c);
        Failure rf;
        run_case(r, rf);
        std::fprintf(stderr, "reduced: %s at node %zu: (%g %g %g %g) vs (%g %g %g %g)\n", rf.what,
                     rf.node, static_cast<double>(rf.a.x), static_cast<double>(rf.a.y),
                     static_cast<double>(rf.a.width), static_cast<double>(rf.a.height),
                     static_cast<double>(rf.b.x), static_cast<double>(rf.b.y),
                     static_cast<double>(rf.b.width), static_cast<double>(rf.b.height));
        dump_case(r);
    } else {
        std::fprintf(stderr, "set MIYOV_LAYOUT_FUZZ_REDUCE=1 to print a minimized tree\n");
    }
    std::abort();
}

} // namespace

#if defined(MIYOV_LIBFUZZER)
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    run_one(data, size);
    return 0;
}
#else
int main() {
    long iterations = 2000;
    if (const std::string env = test_env("MIYOV_LAYOUT_FUZZ_ITERATIONS"); !env.empty()) {
        iterations = std::strtol(env.c_str(), nullptr, 10);
    }
    uint64_t state = 0x9E3779B97F4A7C15ULL;
    std::vector<uint8_t> buf(4096);
    const bool verbose = !test_env("MIYOV_LAYOUT_FUZZ_VERBOSE").empty();
    for (long it = 0; it < iterations; ++it) {
        for (auto &byte : buf) {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            byte = static_cast<uint8_t>(state >> 56);
        }
        if (verbose) {
            std::fprintf(stderr, "iteration %ld\n", it);
        }
        run_one(buf.data(), buf.size());
    }
    std::printf("layout fuzz: %ld random trees passed\n", iterations);
    return EXIT_SUCCESS;
}
#endif
