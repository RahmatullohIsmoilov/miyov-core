// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-layout: Flexbox (CSS Flexible Box Layout §9) and Grid (CSS Grid
// Layout §8, §11) algorithms.
//
// compute() returns a node's border-box size for a pair of inputs:
//   known  sizes already decided by the parent (NaN = not decided)
//   avail  space to size into: a length, INFINITY (max-content) or 0
//          (min-content)
// and, in layout mode, also positions the children (frames relative to the
// node's border box). Measurement results are cached per node; a node whose
// last layout used the same size and that is not dirty is skipped entirely.
//
// Values are clamped to ±kMaxCoordinate and every loop is bounded by the
// number of children or tracks, so any style input terminates with finite
// frames.

#include "layout_impl.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace vexel::layout {

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr size_t kCacheSlots = 8;
constexpr int kMaxDepth = 256;

bool def(float v) { return !std::isnan(v); }
float max0(float v) { return v > 0.0f ? v : 0.0f; } // NaN -> 0
float sane(float v) {
    if (std::isnan(v)) {
        return 0.0f;
    }
    return std::clamp(v, -kMaxCoordinate, kMaxCoordinate);
}

struct Size {
    float w;
    float h;
};

struct Edges {
    float l = 0.0f;
    float t = 0.0f;
    float r = 0.0f;
    float b = 0.0f;
    float h() const { return l + r; }
    float v() const { return t + b; }
};

struct Ctx {
    uint32_t measure_calls = 0;
    uint32_t solves = 0;
    int depth = 0;
};

float resolve(const vx_dimension &d, float basis) {
    switch (d.unit) {
    case VX_UNIT_POINTS:
        return d.value;
    case VX_UNIT_PERCENT:
        return def(basis) && std::isfinite(basis) ? basis * d.value / 100.0f : kNaN;
    default:
        return kNaN;
    }
}

// CSS: min wins over max.
float clamp_minmax(float v, float mn, float mx) {
    if (def(mx) && v > mx) {
        v = mx;
    }
    if (def(mn) && v < mn) {
        v = mn;
    }
    return v;
}

Edges padding_border(const vx_layout_style &s) {
    return Edges{s.padding.left + s.border.left, s.padding.top + s.border.top,
                 s.padding.right + s.border.right, s.padding.bottom + s.border.bottom};
}

Edges margins(const vx_layout_style &s) {
    Edges e{s.margin.left, s.margin.top, s.margin.right, s.margin.bottom};
    if ((s.margin_auto & VX_MARGIN_AUTO_LEFT) != 0U) {
        e.l = 0.0f;
    }
    if ((s.margin_auto & VX_MARGIN_AUTO_TOP) != 0U) {
        e.t = 0.0f;
    }
    if ((s.margin_auto & VX_MARGIN_AUTO_RIGHT) != 0U) {
        e.r = 0.0f;
    }
    if ((s.margin_auto & VX_MARGIN_AUTO_BOTTOM) != 0U) {
        e.b = 0.0f;
    }
    return e;
}

bool in_flow(const vx_layout_node &n) {
    return n.style.display != VX_DISPLAY_NONE && n.style.position != VX_POSITION_ABSOLUTE;
}

bool same(float a, float b) { return (std::isnan(a) && std::isnan(b)) || a == b; }

// `ignore` (kIgnoreWidth/kIgnoreHeight) skips the node's own width/height
// style: used for content size suggestions (automatic minimum sizes).
constexpr uint32_t kIgnoreWidth = 1U;
constexpr uint32_t kIgnoreHeight = 2U;
Size compute(Ctx &c, vx_layout_node &n, Size known, Size avail, Size basis, bool do_layout,
             uint32_t ignore = 0U);

void hide_subtree(vx_layout_node &n) {
    n.frame = vx_rect{0.0f, 0.0f, 0.0f, 0.0f};
    n.dirty = false;
    n.has_layout = false;
    for (auto &ch : n.children) {
        hide_subtree(*ch);
    }
}

// Absolute children: placed in the padding box of `n` (border-box size w x h).
void layout_absolute(Ctx &c, vx_layout_node &n, float w, float h) {
    const vx_layout_style &s = n.style;
    const float cb_w = max0(w - s.border.left - s.border.right);
    const float cb_h = max0(h - s.border.top - s.border.bottom);
    const Edges p = padding_border(s);
    for (auto &chp : n.children) {
        vx_layout_node &ch = *chp;
        if (ch.style.display == VX_DISPLAY_NONE) {
            hide_subtree(ch);
            continue;
        }
        if (ch.style.position != VX_POSITION_ABSOLUTE) {
            continue;
        }
        const vx_layout_style &cs = ch.style;
        const Edges m = margins(cs);
        const float left = resolve(cs.inset_left, cb_w);
        const float right = resolve(cs.inset_right, cb_w);
        const float top = resolve(cs.inset_top, cb_h);
        const float bottom = resolve(cs.inset_bottom, cb_h);
        float kw = resolve(cs.width, cb_w);
        float kh = resolve(cs.height, cb_h);
        if (!def(kw) && def(left) && def(right)) {
            kw = max0(cb_w - left - right - m.h());
        }
        if (!def(kh) && def(top) && def(bottom)) {
            kh = max0(cb_h - top - bottom - m.v());
        }
        const float aw = max0(cb_w - (def(left) ? left : 0.0f) - (def(right) ? right : 0.0f) - m.h());
        const float ah = max0(cb_h - (def(top) ? top : 0.0f) - (def(bottom) ? bottom : 0.0f) - m.v());
        const Size out = compute(c, ch, Size{kw, kh}, Size{aw, ah}, Size{cb_w, cb_h}, true);
        float x = 0.0f;
        float y = 0.0f;
        if (def(left)) {
            x = s.border.left + left + m.l;
        } else if (def(right)) {
            x = s.border.left + cb_w - right - m.r - out.w;
        } else {
            x = p.l + m.l; // static position: content start
        }
        if (def(top)) {
            y = s.border.top + top + m.t;
        } else if (def(bottom)) {
            y = s.border.top + cb_h - bottom - m.b - out.h;
        } else {
            y = p.t + m.t;
        }
        ch.frame = vx_rect{sane(x), sane(y), sane(out.w), sane(out.h)};
    }
}

// ---- leaf ---------------------------------------------------------------------

Size leaf(Ctx &c, vx_layout_node &n, Size known, Size avail, const Edges &p, bool do_layout) {
    float w = known.w;
    float h = known.h;
    if ((!def(w) || !def(h)) && n.measure != nullptr) {
        float aw = def(w) ? w - p.h() : avail.w - p.h();
        float ah = def(h) ? h - p.v() : avail.h - p.v();
        aw = std::isinf(aw) ? aw : max0(aw);
        ah = std::isinf(ah) ? ah : max0(ah);
        ++c.measure_calls;
        const vx_size m = n.measure(&n, vx_size{aw, ah}, n.measure_userdata);
        const float mw = std::isfinite(m.width) ? std::clamp(m.width, 0.0f, kMaxCoordinate) : 0.0f;
        const float mh =
            std::isfinite(m.height) ? std::clamp(m.height, 0.0f, kMaxCoordinate) : 0.0f;
        if (!def(w)) {
            w = mw + p.h();
        }
        if (!def(h)) {
            h = mh + p.v();
        }
    }
    if (!def(w)) {
        w = p.h();
    }
    if (!def(h)) {
        h = p.v();
    }
    if (do_layout) {
        layout_absolute(c, n, w, h);
    }
    return Size{w, h};
}

// ---- flexbox --------------------------------------------------------------------

struct FlexItem {
    vx_layout_node *node = nullptr;
    float ms = 0.0f, me = 0.0f, cs = 0.0f, ce = 0.0f; // margins main start/end, cross start/end
    bool auto_ms = false, auto_me = false, auto_cs = false, auto_ce = false;
    float main_size_style = kNaN;
    float cross_size_style = kNaN;
    float min_main = kNaN, max_main = kNaN, min_cross = kNaN, max_cross = kNaN;
    bool min_auto = false;
    float pb_main = 0.0f, pb_cross = 0.0f;
    float basis = 0.0f;
    bool basis_from_content = false;
    float hypo = 0.0f;
    float cross_for_measure = kNaN;
    float auto_min = kNaN; // computed lazily
    float target = 0.0f;
    bool frozen = false;
    float hypo_cross = 0.0f;
    float target_cross = 0.0f;
    float main_pos = 0.0f;
    float cross_pos = 0.0f;
    uint32_t align = VX_ALIGN_STRETCH;
    float grow = 0.0f;
    float shrink = 1.0f;
    float outer_main() const { return target + ms + me; }
};

struct FlexLine {
    size_t begin = 0;
    size_t end = 0;
    float main = 0.0f;  // inner main size used for this line
    float cross = 0.0f;
    float cross_pos = 0.0f;
};

class Flex {
  public:
    Flex(Ctx &c, vx_layout_node &n, Size known, Size avail, const Edges &p)
        : c_(c), n_(n), s_(n.style), known_(known), avail_(avail), p_(p) {
        row_ = s_.direction == VX_FLEX_ROW || s_.direction == VX_FLEX_ROW_REVERSE;
        reverse_ = s_.direction == VX_FLEX_ROW_REVERSE || s_.direction == VX_FLEX_COLUMN_REVERSE;
    }
    Size run(bool do_layout);

  private:
    float M(Size v) const { return row_ ? v.w : v.h; }
    float C(Size v) const { return row_ ? v.h : v.w; }
    Size make(float main, float cross) const { return row_ ? Size{main, cross} : Size{cross, main}; }
    float auto_min_of(FlexItem &it);
    void resolve_flexible(FlexLine &line);

    Ctx &c_;
    vx_layout_node &n_;
    const vx_layout_style &s_;
    Size known_;
    Size avail_;
    Edges p_;
    bool row_ = true;
    bool reverse_ = false;
    bool min_content_ = false;
    float avail_cross_ = 0.0f;
    float gap_main_ = 0.0f;
    Size child_basis_{kNaN, kNaN};
    std::vector<FlexItem> items_;
};

float Flex::auto_min_of(FlexItem &it) {
    if (!def(it.auto_min)) {
        const Size k = make(kNaN, it.cross_for_measure);
        const Size a = make(0.0f, max0(avail_cross_ - it.cs - it.ce));
        float content = M(compute(c_, *it.node, k, a, child_basis_, false,
                                  row_ ? kIgnoreWidth : kIgnoreHeight));
        if (def(it.main_size_style)) {
            content = std::min(content, it.main_size_style);
        }
        if (def(it.max_main)) {
            content = std::min(content, it.max_main);
        }
        it.auto_min = std::max(content, it.pb_main);
    }
    return it.auto_min;
}

void Flex::resolve_flexible(FlexLine &line) {
    const size_t count = line.end - line.begin;
    if (count == 0) {
        return;
    }
    const float gaps = gap_main_ * static_cast<float>(count - 1);
    float sum_hypo = gaps;
    for (size_t i = line.begin; i < line.end; ++i) {
        FlexItem &it = items_[i];
        sum_hypo += it.hypo + it.ms + it.me;
        it.target = it.hypo;
        it.frozen = false;
    }
    const bool grow = sum_hypo < line.main;
    auto min_for = [&](FlexItem &it, float t) {
        float mn = it.min_main;
        if (it.min_auto) {
            // The automatic minimum never exceeds the content size or the
            // specified size, so it only matters below those.
            const bool cannot_bind = (it.basis_from_content && t >= it.basis) ||
                                     (def(it.main_size_style) && t >= it.main_size_style);
            mn = cannot_bind ? 0.0f : auto_min_of(it);
        }
        return std::max(def(mn) ? mn : 0.0f, it.pb_main);
    };
    for (size_t i = line.begin; i < line.end; ++i) {
        FlexItem &it = items_[i];
        const float factor = grow ? it.grow : it.shrink;
        if (factor <= 0.0f || (grow && it.basis > it.hypo) || (!grow && it.basis < it.hypo)) {
            it.frozen = true;
        }
    }
    auto free_space = [&]() {
        float used = gaps;
        for (size_t i = line.begin; i < line.end; ++i) {
            const FlexItem &it = items_[i];
            used += (it.frozen ? it.target : it.basis) + it.ms + it.me;
        }
        return line.main - used;
    };
    const float initial_free = free_space();
    for (size_t iteration = 0; iteration <= count; ++iteration) {
        bool any = false;
        float sum_factors = 0.0f;
        float sum_scaled = 0.0f;
        for (size_t i = line.begin; i < line.end; ++i) {
            const FlexItem &it = items_[i];
            if (!it.frozen) {
                any = true;
                sum_factors += grow ? it.grow : it.shrink;
                sum_scaled += it.shrink * it.basis;
            }
        }
        if (!any) {
            break;
        }
        float free = free_space();
        if (sum_factors < 1.0f) {
            const float scaled = initial_free * sum_factors;
            if (std::fabs(scaled) < std::fabs(free)) {
                free = scaled;
            }
        }
        float total_violation = 0.0f;
        for (size_t i = line.begin; i < line.end; ++i) {
            FlexItem &it = items_[i];
            if (it.frozen) {
                continue;
            }
            float t = it.basis;
            if (std::isfinite(free) && free != 0.0f) {
                if (grow && sum_factors > 0.0f) {
                    t = it.basis + free * (it.grow / sum_factors);
                } else if (!grow && sum_scaled > 0.0f) {
                    t = it.basis + free * (it.shrink * it.basis / sum_scaled);
                }
            }
            t = sane(t);
            float clamped = t;
            if (def(it.max_main) && clamped > it.max_main) {
                clamped = it.max_main;
            }
            clamped = std::max(clamped, min_for(it, clamped));
            it.target = clamped;
            total_violation += clamped - t;
        }
        for (size_t i = line.begin; i < line.end; ++i) {
            FlexItem &it = items_[i];
            if (it.frozen) {
                continue;
            }
            // Recover the unclamped value's sign from the clamp direction.
            const float floor_v = min_for(it, it.target);
            const bool at_min = it.target <= floor_v + 1e-4f;
            const bool at_max = def(it.max_main) && it.target >= it.max_main - 1e-4f;
            if (std::fabs(total_violation) < 1e-4f || (total_violation > 0.0f && at_min) ||
                (total_violation < 0.0f && at_max)) {
                it.frozen = true;
            }
        }
        if (std::fabs(total_violation) < 1e-4f) {
            break;
        }
    }
    for (size_t i = line.begin; i < line.end; ++i) {
        items_[i].target = sane(items_[i].target);
    }
}

Size Flex::run(bool do_layout) {
    const float pbm = row_ ? p_.h() : p_.v();
    const float pbc = row_ ? p_.v() : p_.h();
    const float inner_main = def(M(known_)) ? max0(M(known_) - pbm) : kNaN;
    float inner_cross = def(C(known_)) ? max0(C(known_) - pbc) : kNaN;
    const float avail_main = def(inner_main) ? inner_main
                             : std::isinf(M(avail_)) ? kInf
                                                     : max0(M(avail_) - pbm);
    avail_cross_ = def(inner_cross) ? inner_cross
                   : std::isinf(C(avail_))      ? kInf
                                                : max0(C(avail_) - pbc);
    min_content_ = !def(inner_main) && avail_main == 0.0f;
    gap_main_ = row_ ? s_.column_gap : s_.row_gap;
    const float gap_cross = row_ ? s_.row_gap : s_.column_gap;
    const bool wrap = s_.wrap != VX_FLEX_NOWRAP;
    child_basis_ = make(inner_main, inner_cross);
    const uint32_t container_align = s_.align_items == VX_ALIGN_AUTO ? uint32_t{VX_ALIGN_STRETCH} : s_.align_items;

    items_.clear();
    for (auto &chp : n_.children) {
        if (!in_flow(*chp)) {
            continue;
        }
        vx_layout_node &ch = *chp;
        const vx_layout_style &cs = ch.style;
        FlexItem it;
        it.node = &ch;
        const Edges m = margins(cs);
        const Edges cp = padding_border(cs);
        const uint32_t ma = cs.margin_auto;
        if (row_) {
            it.ms = reverse_ ? m.r : m.l;
            it.me = reverse_ ? m.l : m.r;
            it.auto_ms = (ma & (reverse_ ? VX_MARGIN_AUTO_RIGHT : VX_MARGIN_AUTO_LEFT)) != 0U;
            it.auto_me = (ma & (reverse_ ? VX_MARGIN_AUTO_LEFT : VX_MARGIN_AUTO_RIGHT)) != 0U;
            it.cs = m.t;
            it.ce = m.b;
            it.auto_cs = (ma & VX_MARGIN_AUTO_TOP) != 0U;
            it.auto_ce = (ma & VX_MARGIN_AUTO_BOTTOM) != 0U;
            it.pb_main = cp.h();
            it.pb_cross = cp.v();
        } else {
            it.ms = reverse_ ? m.b : m.t;
            it.me = reverse_ ? m.t : m.b;
            it.auto_ms = (ma & (reverse_ ? VX_MARGIN_AUTO_BOTTOM : VX_MARGIN_AUTO_TOP)) != 0U;
            it.auto_me = (ma & (reverse_ ? VX_MARGIN_AUTO_TOP : VX_MARGIN_AUTO_BOTTOM)) != 0U;
            it.cs = m.l;
            it.ce = m.r;
            it.auto_cs = (ma & VX_MARGIN_AUTO_LEFT) != 0U;
            it.auto_ce = (ma & VX_MARGIN_AUTO_RIGHT) != 0U;
            it.pb_main = cp.v();
            it.pb_cross = cp.h();
        }
        const vx_dimension &main_dim = row_ ? cs.width : cs.height;
        const vx_dimension &cross_dim = row_ ? cs.height : cs.width;
        it.main_size_style = resolve(main_dim, M(child_basis_));
        it.cross_size_style = resolve(cross_dim, C(child_basis_));
        if (cs.aspect_ratio > 0.0f) {
            const float ar = row_ ? cs.aspect_ratio : 1.0f / cs.aspect_ratio;
            if (!def(it.main_size_style) && def(it.cross_size_style)) {
                it.main_size_style = it.cross_size_style * ar;
            } else if (def(it.main_size_style) && !def(it.cross_size_style)) {
                it.cross_size_style = it.main_size_style / ar;
            }
        }
        it.min_main = resolve(row_ ? cs.min_width : cs.min_height, M(child_basis_));
        it.max_main = resolve(row_ ? cs.max_width : cs.max_height, M(child_basis_));
        it.min_cross = resolve(row_ ? cs.min_height : cs.min_width, C(child_basis_));
        it.max_cross = resolve(row_ ? cs.max_height : cs.max_width, C(child_basis_));
        it.min_auto = (row_ ? cs.min_width.unit : cs.min_height.unit) == VX_UNIT_AUTO;
        it.align = cs.align_self == VX_ALIGN_AUTO ? container_align : cs.align_self;
        if (it.align > VX_ALIGN_STRETCH) {
            it.align = VX_ALIGN_START;
        }
        it.grow = cs.flex_grow;
        it.shrink = cs.flex_shrink;

        it.cross_for_measure = it.cross_size_style;
        if (!def(it.cross_for_measure) && it.align == VX_ALIGN_STRETCH && !it.auto_cs &&
            !it.auto_ce && def(inner_cross) && !wrap) {
            it.cross_for_measure = std::max(
                clamp_minmax(inner_cross - it.cs - it.ce, it.min_cross, it.max_cross), it.pb_cross);
        }
        if (def(it.cross_for_measure)) {
            it.cross_for_measure = clamp_minmax(it.cross_for_measure, it.min_cross, it.max_cross);
        }
        float b = resolve(cs.flex_basis, M(child_basis_));
        if (!def(b)) {
            b = it.main_size_style;
        }
        if (!def(b) || min_content_) {
            const Size k = make(kNaN, it.cross_for_measure);
            const Size a = make(min_content_ ? 0.0f : kInf, max0(avail_cross_ - it.cs - it.ce));
            const float content = M(compute(c_, ch, k, a, child_basis_, false));
            b = def(b) ? std::min(b, content) : content;
            it.basis_from_content = true;
        }
        it.basis = std::max(sane(b), it.pb_main);
        it.hypo = std::max(clamp_minmax(it.basis, it.min_auto ? kNaN : it.min_main, it.max_main),
                           it.pb_main);
        items_.push_back(it);
    }

    // Lines.
    std::vector<FlexLine> lines;
    {
        FlexLine line;
        float used = 0.0f;
        for (size_t i = 0; i < items_.size(); ++i) {
            const float outer = items_[i].hypo + items_[i].ms + items_[i].me;
            const bool first = i == line.begin;
            if (wrap && !first && used + gap_main_ + outer > avail_main + 1e-3f) {
                line.end = i;
                lines.push_back(line);
                line = FlexLine{};
                line.begin = i;
                used = outer;
            } else {
                used += (first ? 0.0f : gap_main_) + outer;
            }
        }
        line.end = items_.size();
        lines.push_back(line);
    }
    float content_main = 0.0f;
    for (auto &line : lines) {
        float sum = 0.0f;
        for (size_t i = line.begin; i < line.end; ++i) {
            sum += items_[i].hypo + items_[i].ms + items_[i].me;
        }
        if (line.end > line.begin) {
            sum += gap_main_ * static_cast<float>(line.end - line.begin - 1);
        }
        if (def(inner_main)) {
            line.main = inner_main;
        } else if (std::isfinite(avail_main) && !min_content_) {
            line.main = std::min(sum, avail_main);
        } else {
            line.main = sum;
        }
        resolve_flexible(line);
        float used = 0.0f;
        for (size_t i = line.begin; i < line.end; ++i) {
            used += items_[i].outer_main();
        }
        if (line.end > line.begin) {
            used += gap_main_ * static_cast<float>(line.end - line.begin - 1);
        }
        content_main = std::max(content_main, def(inner_main) ? inner_main : std::max(line.main, used));
    }
    float container_main_inner = def(inner_main) ? inner_main : content_main;
    if (!def(inner_main)) {
        const float mn = resolve(row_ ? s_.min_width : s_.min_height, kNaN);
        const float mx = resolve(row_ ? s_.max_width : s_.max_height, kNaN);
        container_main_inner = max0(clamp_minmax(container_main_inner + pbm, mn, mx) - pbm);
    }

    // Hypothetical cross sizes.
    for (auto &it : items_) {
        const bool stretched_single_line = !def(it.cross_size_style) && it.align == VX_ALIGN_STRETCH &&
                                           !it.auto_cs && !it.auto_ce && def(inner_cross) && !wrap;
        if (def(it.cross_size_style)) {
            it.hypo_cross = it.cross_size_style;
        } else if (stretched_single_line) {
            // A single line in a definite cross size is exactly that size,
            // and a stretched item takes the line's size, so measuring the
            // content here could never change the result.
            it.hypo_cross = it.cross_for_measure;
        } else {
            const Size k = make(it.target, kNaN);
            const Size a = make(it.target, max0(avail_cross_ - it.cs - it.ce));
            it.hypo_cross = C(compute(c_, *it.node, k, a, child_basis_, false));
        }
        it.hypo_cross =
            std::max(clamp_minmax(sane(it.hypo_cross), it.min_cross, it.max_cross), it.pb_cross);
    }
    float lines_cross = 0.0f;
    for (auto &line : lines) {
        line.cross = 0.0f;
        for (size_t i = line.begin; i < line.end; ++i) {
            line.cross = std::max(line.cross, items_[i].hypo_cross + items_[i].cs + items_[i].ce);
        }
        lines_cross += line.cross;
    }
    lines_cross += gap_cross * static_cast<float>(lines.size() - 1);
    if (!def(inner_cross)) {
        const float mn = resolve(row_ ? s_.min_height : s_.min_width, kNaN);
        const float mx = resolve(row_ ? s_.max_height : s_.max_width, kNaN);
        inner_cross = max0(clamp_minmax(lines_cross + pbc, mn, mx) - pbc);
    }
    if (!wrap && !lines.empty()) {
        lines[0].cross = inner_cross;
    }

    // align-content.
    float line_lead = 0.0f;
    float line_between = 0.0f;
    if (wrap) {
        const float free = inner_cross - lines_cross;
        uint32_t ac = s_.align_content == VX_ALIGN_AUTO ? uint32_t{VX_ALIGN_STRETCH} : s_.align_content;
        const float n = static_cast<float>(lines.size());
        if (free < 0.0f) {
            if (ac == VX_ALIGN_SPACE_BETWEEN || ac == VX_ALIGN_STRETCH) {
                ac = VX_ALIGN_START;
            } else if (ac == VX_ALIGN_SPACE_AROUND || ac == VX_ALIGN_SPACE_EVENLY) {
                ac = VX_ALIGN_CENTER;
            }
        }
        switch (ac) {
        case VX_ALIGN_STRETCH:
            for (auto &line : lines) {
                line.cross += free / n;
            }
            break;
        case VX_ALIGN_END:
            line_lead = free;
            break;
        case VX_ALIGN_CENTER:
            line_lead = free * 0.5f;
            break;
        case VX_ALIGN_SPACE_BETWEEN:
            line_between = lines.size() > 1 ? free / (n - 1.0f) : 0.0f;
            break;
        case VX_ALIGN_SPACE_AROUND:
            line_between = free / n;
            line_lead = line_between * 0.5f;
            break;
        case VX_ALIGN_SPACE_EVENLY:
            line_between = free / (n + 1.0f);
            line_lead = line_between;
            break;
        default:
            break;
        }
    }
    {
        float pos = line_lead;
        for (auto &line : lines) {
            line.cross_pos = pos;
            pos += line.cross + gap_cross + line_between;
        }
        if (s_.wrap == VX_FLEX_WRAP_REVERSE) {
            for (auto &line : lines) {
                line.cross_pos = inner_cross - line.cross_pos - line.cross;
            }
        }
    }

    // Main-axis placement and cross alignment.
    uint32_t jc = s_.justify_content;
    if (jc == VX_ALIGN_AUTO || jc == VX_ALIGN_STRETCH) {
        jc = VX_ALIGN_START;
    }
    for (auto &line : lines) {
        const size_t count = line.end - line.begin;
        if (count == 0) {
            continue;
        }
        float used = gap_main_ * static_cast<float>(count - 1);
        size_t auto_margins = 0;
        for (size_t i = line.begin; i < line.end; ++i) {
            used += items_[i].outer_main();
            auto_margins += (items_[i].auto_ms ? 1U : 0U) + (items_[i].auto_me ? 1U : 0U);
        }
        float free = container_main_inner - used;
        float auto_share = 0.0f;
        float lead = 0.0f;
        float between = 0.0f;
        if (auto_margins > 0) {
            auto_share = free > 0.0f ? free / static_cast<float>(auto_margins) : 0.0f;
        } else {
            uint32_t j = jc;
            const float n = static_cast<float>(count);
            if (free < 0.0f) {
                if (j == VX_ALIGN_SPACE_BETWEEN) {
                    j = VX_ALIGN_START;
                } else if (j == VX_ALIGN_SPACE_AROUND || j == VX_ALIGN_SPACE_EVENLY) {
                    j = VX_ALIGN_CENTER;
                }
            }
            switch (j) {
            case VX_ALIGN_END:
                lead = free;
                break;
            case VX_ALIGN_CENTER:
                lead = free * 0.5f;
                break;
            case VX_ALIGN_SPACE_BETWEEN:
                between = count > 1 ? free / (n - 1.0f) : 0.0f;
                break;
            case VX_ALIGN_SPACE_AROUND:
                between = free / n;
                lead = between * 0.5f;
                break;
            case VX_ALIGN_SPACE_EVENLY:
                between = free / (n + 1.0f);
                lead = between;
                break;
            default:
                break;
            }
        }
        float pos = lead;
        const bool wrap_reverse = s_.wrap == VX_FLEX_WRAP_REVERSE;
        for (size_t i = line.begin; i < line.end; ++i) {
            FlexItem &it = items_[i];
            pos += it.ms + (it.auto_ms ? auto_share : 0.0f);
            it.main_pos = pos;
            pos += it.target + it.me + (it.auto_me ? auto_share : 0.0f) + gap_main_ + between;
            if (reverse_) {
                it.main_pos = container_main_inner - it.main_pos - it.target;
            }
            // Cross size and alignment within the line.
            const bool stretch = it.align == VX_ALIGN_STRETCH && !def(it.cross_size_style) &&
                                 !it.auto_cs && !it.auto_ce;
            it.target_cross = stretch ? std::max(clamp_minmax(line.cross - it.cs - it.ce,
                                                              it.min_cross, it.max_cross),
                                                 it.pb_cross)
                                      : it.hypo_cross;
            const float outer = it.target_cross + it.cs + it.ce;
            const float cfree = line.cross - outer;
            float off = 0.0f;
            if (it.auto_cs || it.auto_ce) {
                const float share = cfree > 0.0f ? cfree : 0.0f;
                if (it.auto_cs && it.auto_ce) {
                    off = share * 0.5f;
                } else if (it.auto_cs) {
                    off = share;
                }
            } else {
                uint32_t a = it.align;
                if (wrap_reverse) {
                    if (a == VX_ALIGN_START) {
                        a = VX_ALIGN_END;
                    } else if (a == VX_ALIGN_END) {
                        a = VX_ALIGN_START;
                    }
                }
                if (a == VX_ALIGN_END) {
                    off = cfree;
                } else if (a == VX_ALIGN_CENTER) {
                    off = cfree * 0.5f;
                }
            }
            it.cross_pos = line.cross_pos + off + it.cs;
        }
    }

    float main_size = def(M(known_)) ? M(known_) : container_main_inner + pbm;
    float cross_size = def(C(known_)) ? C(known_) : inner_cross + pbc;
    main_size = std::max(sane(main_size), pbm);
    cross_size = std::max(sane(cross_size), pbc);
    const Size out = make(main_size, cross_size);

    if (do_layout) {
        const Size final_basis = make(container_main_inner, inner_cross);
        for (auto &it : items_) {
            const Size k = make(it.target, it.target_cross);
            const Size got = compute(c_, *it.node, k, k, final_basis, true);
            const float x = row_ ? it.main_pos : it.cross_pos;
            const float y = row_ ? it.cross_pos : it.main_pos;
            it.node->frame = vx_rect{sane(p_.l + x), sane(p_.t + y), sane(got.w), sane(got.h)};
        }
        for (auto &chp : n_.children) {
            if (chp->style.display == VX_DISPLAY_NONE) {
                hide_subtree(*chp);
            }
        }
        layout_absolute(c_, n_, out.w, out.h);
    }
    return out;
}

// ---- grid --------------------------------------------------------------------------

struct Track {
    vx_grid_track def{};
    float base = 0.0f;
    float limit = 0.0f;
    bool intrinsic_min = false;
    bool intrinsic_max = false;
    bool limit_seen = false;
    bool fr = false;
    float frv = 0.0f;
    float pos = 0.0f;
};

struct GridItem {
    vx_layout_node *node = nullptr;
    int32_t col = 0;
    int32_t row = 0;
    int32_t col_span = 1;
    int32_t row_span = 1;
    Edges m;
};

int32_t resolve_line(int32_t line, size_t explicit_count) {
    if (line == 0) {
        return -1;
    }
    if (line > 0) {
        return line - 1;
    }
    const int32_t idx = static_cast<int32_t>(explicit_count) + 1 + line;
    return std::max(idx, 0);
}

class Occupancy {
  public:
    explicit Occupancy(int32_t minor) : minor_(std::max(minor, 1)) {}
    bool free(int32_t major, int32_t minor, int32_t major_span, int32_t minor_span) const {
        for (int32_t r = major; r < major + major_span; ++r) {
            if (static_cast<size_t>(r) >= rows_.size()) {
                break;
            }
            const auto &row = rows_[static_cast<size_t>(r)];
            for (int32_t c = minor; c < minor + minor_span; ++c) {
                if (static_cast<size_t>(c) < row.size() && row[static_cast<size_t>(c)] != 0U) {
                    return false;
                }
            }
        }
        return true;
    }
    void mark(int32_t major, int32_t minor, int32_t major_span, int32_t minor_span) {
        if (rows_.size() < static_cast<size_t>(major + major_span)) {
            rows_.resize(static_cast<size_t>(major + major_span));
        }
        for (int32_t r = major; r < major + major_span; ++r) {
            auto &row = rows_[static_cast<size_t>(r)];
            if (row.size() < static_cast<size_t>(minor + minor_span)) {
                row.resize(static_cast<size_t>(minor + minor_span), 0U);
            }
            for (int32_t c = minor; c < minor + minor_span; ++c) {
                row[static_cast<size_t>(c)] = 1U;
            }
        }
    }
    int32_t minor_count() const { return minor_; }

  private:
    int32_t minor_;
    std::vector<std::vector<uint8_t>> rows_;
};

class Grid {
  public:
    Grid(Ctx &c, vx_layout_node &n, Size known, Size avail, const Edges &p)
        : c_(c), n_(n), s_(n.style), known_(known), avail_(avail), p_(p) {}
    Size run(bool do_layout);

  private:
    void place();
    void size_axis(bool columns, float inner, float avail);
    float span_size(const std::vector<Track> &tracks, int32_t start, int32_t span, float gap) const;
    void contribution(const GridItem &it, bool columns, float &min_c, float &max_c);

    Ctx &c_;
    vx_layout_node &n_;
    const vx_layout_style &s_;
    Size known_;
    Size avail_;
    Edges p_;
    std::vector<GridItem> items_;
    std::vector<Track> cols_;
    std::vector<Track> rows_;
    Size child_basis_{kNaN, kNaN};
};

void Grid::place() {
    const bool row_flow = s_.grid_auto_flow == VX_GRID_FLOW_ROW;
    const size_t ex_cols = n_.grid_columns.size();
    const size_t ex_rows = n_.grid_rows.size();
    const int32_t max_tracks = static_cast<int32_t>(kMaxTracks);
    items_.clear();
    for (auto &chp : n_.children) {
        if (!in_flow(*chp)) {
            continue;
        }
        const vx_layout_style &cs = chp->style;
        GridItem it;
        it.node = chp.get();
        it.m = margins(cs);
        it.col_span = std::clamp(static_cast<int32_t>(std::max(cs.grid_column_span, 1U)), 1, max_tracks);
        it.row_span = std::clamp(static_cast<int32_t>(std::max(cs.grid_row_span, 1U)), 1, max_tracks);
        it.col = resolve_line(cs.grid_column_start, ex_cols);
        it.row = resolve_line(cs.grid_row_start, ex_rows);
        if (it.col >= 0) {
            it.col = std::min(it.col, max_tracks - it.col_span);
        }
        if (it.row >= 0) {
            it.row = std::min(it.row, max_tracks * 64 - it.row_span);
        }
        items_.push_back(it);
    }
    // Work in (major, minor) coordinates: major = rows for row flow.
    auto major_of = [&](GridItem &it) -> int32_t & { return row_flow ? it.row : it.col; };
    auto minor_of = [&](GridItem &it) -> int32_t & { return row_flow ? it.col : it.row; };
    auto major_span = [&](const GridItem &it) { return row_flow ? it.row_span : it.col_span; };
    auto minor_span = [&](const GridItem &it) { return row_flow ? it.col_span : it.row_span; };
    int32_t minor_count = static_cast<int32_t>(row_flow ? ex_cols : ex_rows);
    for (auto &it : items_) {
        const int32_t mi = minor_of(it);
        minor_count = std::max(minor_count, (mi >= 0 ? mi : 0) + minor_span(it));
    }
    minor_count = std::clamp(minor_count, 1, max_tracks);
    Occupancy occ(minor_count);
    // 1. Fully placed items.
    for (auto &it : items_) {
        if (it.col >= 0 && it.row >= 0) {
            occ.mark(major_of(it), minor_of(it), major_span(it), minor_span(it));
        }
    }
    // 2. Items locked to a major line (row, for row flow): first free minor slot.
    for (auto &it : items_) {
        if (major_of(it) >= 0 && minor_of(it) < 0) {
            int32_t m = 0;
            while (m + minor_span(it) <= minor_count &&
                   !occ.free(major_of(it), m, major_span(it), minor_span(it))) {
                ++m;
            }
            if (m + minor_span(it) > minor_count) {
                m = std::max(0, minor_count - minor_span(it)); // overlap rather than grow
            }
            minor_of(it) = m;
            occ.mark(major_of(it), m, major_span(it), minor_span(it));
        }
    }
    // 3. Everything else with the auto-placement cursor.
    int32_t cur_major = 0;
    int32_t cur_minor = 0;
    for (auto &it : items_) {
        if (major_of(it) >= 0) {
            continue;
        }
        const int32_t ms = major_span(it);
        const int32_t ns = minor_span(it);
        if (minor_of(it) >= 0) { // locked to a minor line: next free major from the cursor
            int32_t r = cur_major;
            while (!occ.free(r, minor_of(it), ms, ns)) {
                ++r;
            }
            major_of(it) = r;
            occ.mark(r, minor_of(it), ms, ns);
            cur_major = r;
            cur_minor = minor_of(it) + ns;
            continue;
        }
        for (;;) {
            if (cur_minor + ns > minor_count) {
                ++cur_major;
                cur_minor = 0;
                if (ns > minor_count) { // wider than the grid: it gets its own line
                    break;
                }
            }
            if (occ.free(cur_major, cur_minor, ms, ns)) {
                break;
            }
            ++cur_minor;
        }
        major_of(it) = cur_major;
        minor_of(it) = cur_minor;
        occ.mark(cur_major, cur_minor, ms, ns);
        cur_minor += ns;
    }
    // Track lists: explicit, then implicit ones of the auto size.
    int32_t ncols = static_cast<int32_t>(ex_cols);
    int32_t nrows = static_cast<int32_t>(ex_rows);
    for (const auto &it : items_) {
        ncols = std::max(ncols, it.col + it.col_span);
        nrows = std::max(nrows, it.row + it.row_span);
    }
    auto make_tracks = [&](std::vector<Track> &out, int32_t count,
                           const std::vector<vx_grid_track> &explicit_tracks,
                           const vx_grid_track &implicit) {
        out.assign(static_cast<size_t>(std::max(count, 0)), Track{});
        for (size_t i = 0; i < out.size(); ++i) {
            out[i].def = i < explicit_tracks.size() ? explicit_tracks[i] : implicit;
        }
    };
    make_tracks(cols_, ncols, n_.grid_columns, s_.grid_auto_columns);
    make_tracks(rows_, nrows, n_.grid_rows, s_.grid_auto_rows);
}

float Grid::span_size(const std::vector<Track> &tracks, int32_t start, int32_t span,
                      float gap) const {
    float total = 0.0f;
    for (int32_t i = start; i < start + span && static_cast<size_t>(i) < tracks.size(); ++i) {
        total += tracks[static_cast<size_t>(i)].base;
    }
    return total + gap * static_cast<float>(std::max(span - 1, 0));
}

void Grid::contribution(const GridItem &it, bool columns, float &min_c, float &max_c) {
    vx_layout_node &ch = *it.node;
    if (columns) {
        min_c = compute(c_, ch, Size{kNaN, kNaN}, Size{0.0f, kInf}, child_basis_, false).w + it.m.h();
        max_c = compute(c_, ch, Size{kNaN, kNaN}, Size{kInf, kInf}, child_basis_, false).w + it.m.h();
    } else {
        const float area_w = span_size(cols_, it.col, it.col_span, s_.column_gap);
        uint32_t js = ch.style.justify_self == VX_ALIGN_AUTO ? s_.justify_items : ch.style.justify_self;
        if (js == VX_ALIGN_AUTO) {
            js = VX_ALIGN_STRETCH;
        }
        const bool stretch = js == VX_ALIGN_STRETCH && ch.style.width.unit == VX_UNIT_AUTO;
        const float kw = stretch ? max0(area_w - it.m.h()) : kNaN;
        const float h = compute(c_, ch, Size{kw, kNaN}, Size{max0(area_w - it.m.h()), kInf},
                                child_basis_, false)
                            .h +
                        it.m.v();
        min_c = h;
        max_c = h;
    }
    min_c = sane(min_c);
    max_c = sane(max_c);
}

void Grid::size_axis(bool columns, float inner, float avail) {
    std::vector<Track> &tracks = columns ? cols_ : rows_;
    const float gap = columns ? s_.column_gap : s_.row_gap;
    const float gaps = gap * static_cast<float>(tracks.empty() ? 0 : tracks.size() - 1);
    for (auto &t : tracks) {
        const vx_track_size &mn = t.def.min;
        const vx_track_size &mx = t.def.max;
        t.base = 0.0f;
        t.intrinsic_min = false;
        switch (mn.unit) {
        case VX_TRACK_POINTS:
            t.base = mn.value;
            break;
        case VX_TRACK_PERCENT:
            if (def(inner)) {
                t.base = inner * mn.value / 100.0f;
            } else {
                t.intrinsic_min = true;
            }
            break;
        default:
            t.intrinsic_min = true;
            break;
        }
        t.fr = mx.unit == VX_TRACK_FR;
        t.frv = t.fr ? mx.value : 0.0f;
        t.intrinsic_max = false;
        t.limit_seen = false;
        switch (mx.unit) {
        case VX_TRACK_POINTS:
            t.limit = mx.value;
            break;
        case VX_TRACK_PERCENT:
            if (def(inner)) {
                t.limit = inner * mx.value / 100.0f;
            } else {
                t.limit = kInf;
                t.intrinsic_max = true;
            }
            break;
        case VX_TRACK_FR:
            t.limit = kInf;
            break;
        default:
            t.limit = kInf;
            t.intrinsic_max = true;
            break;
        }
        if (t.limit < t.base) {
            t.limit = t.base;
        }
    }
    auto track_at = [&](const GridItem &it) { return columns ? it.col : it.row; };
    auto span_of = [&](const GridItem &it) { return columns ? it.col_span : it.row_span; };
    // Items spanning one track.
    for (const auto &it : items_) {
        if (span_of(it) != 1) {
            continue;
        }
        Track &t = tracks[static_cast<size_t>(track_at(it))];
        if (!t.intrinsic_min && !t.intrinsic_max) {
            continue;
        }
        float min_c = 0.0f;
        float max_c = 0.0f;
        contribution(it, columns, min_c, max_c);
        if (t.intrinsic_min) {
            t.base = std::max(t.base, t.def.min.unit == VX_TRACK_MAX_CONTENT ? max_c : min_c);
        }
        if (t.intrinsic_max) {
            const float v = t.def.max.unit == VX_TRACK_MIN_CONTENT ? min_c : max_c;
            t.limit = t.limit_seen ? std::max(t.limit, v) : v;
            t.limit_seen = true;
        }
        if (t.fr) {
            t.limit_seen = true;
            t.limit = std::max(t.limit_seen && std::isfinite(t.limit) ? t.limit : 0.0f, max_c);
        }
    }
    for (auto &t : tracks) {
        if (t.intrinsic_max && !t.limit_seen) {
            t.limit = t.base;
        }
        if (!t.fr) {
            t.limit = std::max(t.limit, t.base);
        }
    }
    // Items spanning several tracks: spread what does not fit over the
    // spanned tracks with an intrinsic minimum (else over all of them).
    for (const auto &it : items_) {
        const int32_t span = span_of(it);
        if (span <= 1) {
            continue;
        }
        const int32_t start = track_at(it);
        float min_c = 0.0f;
        float max_c = 0.0f;
        contribution(it, columns, min_c, max_c);
        float have = gap * static_cast<float>(span - 1);
        int32_t flexible = 0;
        for (int32_t i = start; i < start + span; ++i) {
            const Track &t = tracks[static_cast<size_t>(i)];
            have += t.base;
            flexible += t.intrinsic_min ? 1 : 0;
        }
        const float extra = min_c - have;
        if (extra > 0.0f) {
            const int32_t share_count = flexible > 0 ? flexible : span;
            for (int32_t i = start; i < start + span; ++i) {
                Track &t = tracks[static_cast<size_t>(i)];
                if (flexible == 0 || t.intrinsic_min) {
                    t.base += extra / static_cast<float>(share_count);
                    if (!t.fr) {
                        t.limit = std::max(t.limit, t.base);
                    }
                }
            }
        }
        // Growth limits of intrinsic tracks also cover the max-content size.
        float have_limit = gap * static_cast<float>(span - 1);
        int32_t intrinsic = 0;
        for (int32_t i = start; i < start + span; ++i) {
            const Track &t = tracks[static_cast<size_t>(i)];
            have_limit += std::isfinite(t.limit) ? t.limit : t.base;
            intrinsic += t.intrinsic_max ? 1 : 0;
        }
        const float extra_limit = max_c - have_limit;
        if (extra_limit > 0.0f && intrinsic > 0) {
            for (int32_t i = start; i < start + span; ++i) {
                Track &t = tracks[static_cast<size_t>(i)];
                if (t.intrinsic_max) {
                    t.limit += extra_limit / static_cast<float>(intrinsic);
                }
            }
        }
    }
    // Maximize: grow non-flexible tracks towards their limits.
    {
        float used = gaps;
        for (const auto &t : tracks) {
            used += t.base;
        }
        float free = def(inner) ? inner - used : (std::isinf(avail) ? kInf : avail - used);
        if (avail == 0.0f && !def(inner)) {
            free = 0.0f; // min-content: stay at the minimum
        }
        for (size_t round = 0; round < tracks.size() + 1 && free > 1e-4f; ++round) {
            size_t growable = 0;
            for (const auto &t : tracks) {
                growable += (!t.fr && t.base < t.limit) ? 1U : 0U;
            }
            if (growable == 0) {
                break;
            }
            const float share = std::isinf(free) ? kInf : free / static_cast<float>(growable);
            for (auto &t : tracks) {
                if (!t.fr && t.base < t.limit) {
                    const float add = std::min(share, t.limit - t.base);
                    t.base += add;
                    if (std::isfinite(free)) {
                        free -= add;
                    }
                }
            }
            if (std::isinf(free)) {
                break;
            }
        }
    }
    // Flexible tracks.
    bool any_fr = false;
    for (const auto &t : tracks) {
        any_fr = any_fr || t.fr;
    }
    if (any_fr) {
        float space = def(inner) ? inner : kNaN;
        if (!def(space) && std::isfinite(avail) && avail > 0.0f) {
            space = kNaN; // indefinite container: size from content below
        }
        if (def(space)) {
            std::vector<bool> inflexible(tracks.size(), false);
            float fraction = 0.0f;
            for (size_t round = 0; round <= tracks.size(); ++round) {
                float leftover = space - gaps;
                float sum_fr = 0.0f;
                for (size_t i = 0; i < tracks.size(); ++i) {
                    if (tracks[i].fr && !inflexible[i]) {
                        sum_fr += tracks[i].frv;
                    } else {
                        leftover -= tracks[i].base;
                    }
                }
                fraction = max0(leftover) / std::max(sum_fr, 1.0f);
                bool changed = false;
                for (size_t i = 0; i < tracks.size(); ++i) {
                    if (tracks[i].fr && !inflexible[i] && tracks[i].base > fraction * tracks[i].frv) {
                        inflexible[i] = true;
                        changed = true;
                    }
                }
                if (!changed) {
                    break;
                }
            }
            for (size_t i = 0; i < tracks.size(); ++i) {
                if (tracks[i].fr && !inflexible[i]) {
                    tracks[i].base = std::max(tracks[i].base, fraction * tracks[i].frv);
                }
            }
        } else {
            float fraction = 0.0f;
            for (const auto &t : tracks) {
                if (t.fr) {
                    const float content = std::isfinite(t.limit) ? std::max(t.limit, t.base) : t.base;
                    fraction = std::max(fraction, content / std::max(t.frv, 1.0f));
                }
            }
            if (avail == 0.0f) {
                fraction = 0.0f; // min-content
            }
            for (auto &t : tracks) {
                if (t.fr) {
                    t.base = std::max(t.base, fraction * t.frv);
                }
            }
        }
    }
    // Stretch auto tracks into the remaining space ("normal" content alignment).
    const uint32_t content_align = columns ? s_.justify_content : s_.align_content;
    if (def(inner) && (content_align == VX_ALIGN_AUTO || content_align == VX_ALIGN_STRETCH)) {
        float used = gaps;
        size_t autos = 0;
        for (const auto &t : tracks) {
            used += t.base;
            autos += t.def.max.unit == VX_TRACK_AUTO ? 1U : 0U;
        }
        const float free = inner - used;
        if (free > 0.0f && autos > 0 && !any_fr) {
            for (auto &t : tracks) {
                if (t.def.max.unit == VX_TRACK_AUTO) {
                    t.base += free / static_cast<float>(autos);
                }
            }
        }
    }
    for (auto &t : tracks) {
        t.base = sane(t.base);
    }
}

Size Grid::run(bool do_layout) {
    const float inner_w = def(known_.w) ? max0(known_.w - p_.h()) : kNaN;
    const float inner_h = def(known_.h) ? max0(known_.h - p_.v()) : kNaN;
    const float avail_w = def(inner_w) ? inner_w : std::isinf(avail_.w) ? kInf : max0(avail_.w - p_.h());
    const float avail_h = def(inner_h) ? inner_h : std::isinf(avail_.h) ? kInf : max0(avail_.h - p_.v());
    child_basis_ = Size{inner_w, inner_h};
    place();
    size_axis(true, inner_w, avail_w);
    size_axis(false, inner_h, avail_h);

    auto total = [](const std::vector<Track> &tracks, float gap) {
        float sum = 0.0f;
        for (const auto &t : tracks) {
            sum += t.base;
        }
        return sum + gap * static_cast<float>(tracks.empty() ? 0 : tracks.size() - 1);
    };
    const float content_w = total(cols_, s_.column_gap);
    const float content_h = total(rows_, s_.row_gap);
    float w = def(known_.w) ? known_.w
                            : clamp_minmax(content_w + p_.h(), resolve(s_.min_width, kNaN),
                                           resolve(s_.max_width, kNaN));
    float h = def(known_.h) ? known_.h
                            : clamp_minmax(content_h + p_.v(), resolve(s_.min_height, kNaN),
                                           resolve(s_.max_height, kNaN));
    w = std::max(sane(w), p_.h());
    h = std::max(sane(h), p_.v());
    if (!do_layout) {
        return Size{w, h};
    }
    auto place_tracks = [](std::vector<Track> &tracks, float inner, float gap, uint32_t align) {
        float sum = 0.0f;
        for (const auto &t : tracks) {
            sum += t.base;
        }
        const size_t n = tracks.size();
        sum += gap * static_cast<float>(n == 0 ? 0 : n - 1);
        const float free = inner - sum;
        float lead = 0.0f;
        float between = 0.0f;
        const float nf = static_cast<float>(n);
        if (free > 0.0f && n > 0) {
            switch (align) {
            case VX_ALIGN_END:
                lead = free;
                break;
            case VX_ALIGN_CENTER:
                lead = free * 0.5f;
                break;
            case VX_ALIGN_SPACE_BETWEEN:
                between = n > 1 ? free / (nf - 1.0f) : 0.0f;
                break;
            case VX_ALIGN_SPACE_AROUND:
                between = free / nf;
                lead = between * 0.5f;
                break;
            case VX_ALIGN_SPACE_EVENLY:
                between = free / (nf + 1.0f);
                lead = between;
                break;
            default:
                break;
            }
        } else if (free < 0.0f && align == VX_ALIGN_CENTER) {
            lead = free * 0.5f;
        }
        float pos = lead;
        for (auto &t : tracks) {
            t.pos = pos;
            pos += t.base + gap + between;
        }
    };
    const float inner_final_w = w - p_.h();
    const float inner_final_h = h - p_.v();
    place_tracks(cols_, inner_final_w, s_.column_gap, s_.justify_content);
    place_tracks(rows_, inner_final_h, s_.row_gap, s_.align_content);
    const Size final_basis{inner_final_w, inner_final_h};
    for (auto &it : items_) {
        vx_layout_node &ch = *it.node;
        const vx_layout_style &cs = ch.style;
        const Track &c0 = cols_[static_cast<size_t>(it.col)];
        const Track &r0 = rows_[static_cast<size_t>(it.row)];
        const float area_w = span_size(cols_, it.col, it.col_span, s_.column_gap);
        const float area_h = span_size(rows_, it.row, it.row_span, s_.row_gap);
        uint32_t js = cs.justify_self == VX_ALIGN_AUTO ? s_.justify_items : cs.justify_self;
        uint32_t as = cs.align_self == VX_ALIGN_AUTO ? s_.align_items : cs.align_self;
        if (js == VX_ALIGN_AUTO || js > VX_ALIGN_STRETCH) {
            js = js == VX_ALIGN_AUTO ? VX_ALIGN_STRETCH : VX_ALIGN_START;
        }
        if (as == VX_ALIGN_AUTO || as > VX_ALIGN_STRETCH) {
            as = as == VX_ALIGN_AUTO ? VX_ALIGN_STRETCH : VX_ALIGN_START;
        }
        const bool auto_l = (cs.margin_auto & VX_MARGIN_AUTO_LEFT) != 0U;
        const bool auto_r = (cs.margin_auto & VX_MARGIN_AUTO_RIGHT) != 0U;
        const bool auto_t = (cs.margin_auto & VX_MARGIN_AUTO_TOP) != 0U;
        const bool auto_b = (cs.margin_auto & VX_MARGIN_AUTO_BOTTOM) != 0U;
        float kw = resolve(cs.width, final_basis.w);
        float kh = resolve(cs.height, final_basis.h);
        if (!def(kw) && js == VX_ALIGN_STRETCH && !auto_l && !auto_r &&
            !(cs.aspect_ratio > 0.0f && def(kh))) {
            kw = max0(area_w - it.m.h());
        }
        if (!def(kh) && as == VX_ALIGN_STRETCH && !auto_t && !auto_b &&
            !(cs.aspect_ratio > 0.0f && def(kw) && cs.width.unit != VX_UNIT_AUTO)) {
            kh = max0(area_h - it.m.v());
        }
        if (def(kw)) {
            kw = clamp_minmax(kw, resolve(cs.min_width, final_basis.w), resolve(cs.max_width, final_basis.w));
        }
        if (def(kh)) {
            kh = clamp_minmax(kh, resolve(cs.min_height, final_basis.h),
                              resolve(cs.max_height, final_basis.h));
        }
        const Size got = compute(c_, ch, Size{kw, kh}, Size{max0(area_w - it.m.h()), max0(area_h - it.m.v())},
                                 final_basis, true);
        auto align_in = [](uint32_t a, bool auto_start, bool auto_end, float free) {
            if (auto_start && auto_end) {
                return max0(free) * 0.5f;
            }
            if (auto_start) {
                return max0(free);
            }
            if (auto_end) {
                return 0.0f;
            }
            if (a == VX_ALIGN_END) {
                return free;
            }
            if (a == VX_ALIGN_CENTER) {
                return free * 0.5f;
            }
            return 0.0f;
        };
        const float x = c0.pos + it.m.l + align_in(js, auto_l, auto_r, area_w - it.m.h() - got.w);
        const float y = r0.pos + it.m.t + align_in(as, auto_t, auto_b, area_h - it.m.v() - got.h);
        ch.frame = vx_rect{sane(p_.l + x), sane(p_.t + y), sane(got.w), sane(got.h)};
    }
    for (auto &chp : n_.children) {
        if (chp->style.display == VX_DISPLAY_NONE) {
            hide_subtree(*chp);
        }
    }
    layout_absolute(c_, n_, w, h);
    return Size{w, h};
}

// ---- dispatch ---------------------------------------------------------------------------

Size compute(Ctx &c, vx_layout_node &n, Size known, Size avail, Size basis, bool do_layout,
             uint32_t ignore) {
    const vx_layout_style &s = n.style;
    if (s.display == VX_DISPLAY_NONE) {
        if (do_layout) {
            hide_subtree(n);
        }
        return Size{0.0f, 0.0f};
    }
    const Edges p = padding_border(s);
    const float min_w = resolve(s.min_width, basis.w);
    const float max_w = resolve(s.max_width, basis.w);
    const float min_h = resolve(s.min_height, basis.h);
    const float max_h = resolve(s.max_height, basis.h);
    if (!def(known.w) && (ignore & kIgnoreWidth) == 0U) {
        known.w = resolve(s.width, basis.w);
    }
    if (!def(known.h) && (ignore & kIgnoreHeight) == 0U) {
        known.h = resolve(s.height, basis.h);
    }
    if (s.aspect_ratio > 0.0f) {
        if (def(known.w) && !def(known.h)) {
            known.h = known.w / s.aspect_ratio;
        } else if (def(known.h) && !def(known.w)) {
            known.w = known.h * s.aspect_ratio;
        }
    }
    if (def(known.w)) {
        known.w = std::max(sane(clamp_minmax(known.w, min_w, max_w)), p.h());
    }
    if (def(known.h)) {
        known.h = std::max(sane(clamp_minmax(known.h, min_h, max_h)), p.v());
    }
    // With both sizes known, the available space no longer matters: the
    // node's own size is fixed and its children get their available space
    // from that size. Ignoring it here keeps the cache warm when an
    // ancestor's size changes (e.g. a sibling paragraph grew by one line).
    const bool fixed = def(known.w) && def(known.h);
    // The percentage basis only feeds this node's own width/height/min/max
    // (resolved above); children resolve percentages against this node.
    // Without percentages in an axis it is not part of the key, so a
    // growing container does not invalidate its fixed-size children.
    auto pct = [](const vx_dimension &d) { return d.unit == VX_UNIT_PERCENT; };
    const Size key_basis{pct(s.width) || pct(s.min_width) || pct(s.max_width) ? basis.w : kNaN,
                         pct(s.height) || pct(s.min_height) || pct(s.max_height) ? basis.h : kNaN};
    auto matches = [&](const CacheEntry &e) {
        return same(e.known_w, known.w) && same(e.known_h, known.h) &&
               (fixed || (same(e.avail_w, avail.w) && same(e.avail_h, avail.h))) && same(e.basis_w, key_basis.w) &&
               same(e.basis_h, key_basis.h);
    };
    if (!do_layout) {
        for (const auto &e : n.cache) {
            if (e.ignore == ignore && matches(e)) {
                return Size{e.out_w, e.out_h};
            }
        }
    } else if (n.has_layout && !n.dirty && matches(n.layout_key)) {
        return Size{n.layout_key.out_w, n.layout_key.out_h};
    }
    ++c.solves;
    Size out{0.0f, 0.0f};
    if (c.depth >= kMaxDepth) {
        out = Size{def(known.w) ? known.w : p.h(), def(known.h) ? known.h : p.v()};
    } else {
        ++c.depth;
        bool has_flow = false;
        for (const auto &ch : n.children) {
            has_flow = has_flow || in_flow(*ch);
        }
        if (!has_flow) {
            out = leaf(c, n, known, avail, p, do_layout);
        } else if (s.display == VX_DISPLAY_GRID) {
            out = Grid(c, n, known, avail, p).run(do_layout);
        } else {
            out = Flex(c, n, known, avail, p).run(do_layout);
        }
        --c.depth;
    }
    if (!def(known.w)) {
        out.w = std::max(clamp_minmax(out.w, min_w, max_w), p.h());
        if (s.aspect_ratio > 0.0f && def(known.h)) {
            out.w = known.h * s.aspect_ratio;
        }
    }
    if (!def(known.h)) {
        out.h = std::max(clamp_minmax(out.h, min_h, max_h), p.v());
        if (s.aspect_ratio > 0.0f && def(known.w)) {
            out.h = known.w / s.aspect_ratio;
        }
    }
    out.w = sane(out.w);
    out.h = sane(out.h);
    if (!do_layout) {
        if (n.cache.size() >= kCacheSlots) {
            n.cache.erase(n.cache.begin());
        }
        n.cache.push_back(
            CacheEntry{known.w, known.h, avail.w, avail.h, key_basis.w, key_basis.h, out.w, out.h, ignore});
    } else {
        n.has_layout = true;
        n.layout_key = CacheEntry{known.w, known.h, avail.w, avail.h, key_basis.w, key_basis.h, out.w, out.h, 0U};
        n.dirty = false;
    }
    return out;
}

} // namespace

void solve_root(vx_layout_node &root, vx_size available) {
    Ctx c;
    const float aw = std::isinf(available.width) ? kInf : std::min(available.width, kMaxCoordinate);
    const float ah = std::isinf(available.height) ? kInf : std::min(available.height, kMaxCoordinate);
    // An auto-sized root fills finite available space.
    Size known{kNaN, kNaN};
    if (root.style.width.unit == VX_UNIT_AUTO && std::isfinite(aw)) {
        known.w = aw;
    }
    if (root.style.height.unit == VX_UNIT_AUTO && std::isfinite(ah)) {
        known.h = ah;
    }
    const Size basis{std::isfinite(aw) ? aw : kNaN, std::isfinite(ah) ? ah : kNaN};
    const Size out = compute(c, root, known, Size{aw, ah}, basis, true);
    const Edges m = margins(root.style);
    root.frame = vx_rect{sane(m.l), sane(m.t), out.w, out.h};
    root.stats_measure_calls = c.measure_calls;
    root.stats_solves = c.solves;
}

} // namespace vexel::layout
