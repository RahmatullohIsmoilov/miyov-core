// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-ui (Layer 2), Phase 4 widget pack: ProgressBar, Tooltip, Image,
// Splitter and TabView.
//
//   ProgressBar  value in a range, published as PROGRESS_BAR with its
//                numeric value and "45%"; not focusable (like a label)
//   Tooltip      an overlay child of the widget it describes: shown after a
//                hover delay or at once on keyboard focus, closed by
//                Escape, a click or leaving; its text is also the parent's
//                accessible description
//   Image        RGBA8 pixels resampled once per size and display scale
//                (only the visible part), drawn as one image quad
//   Splitter     its first two children with a draggable, focusable divider
//                (a SPLITTER node with a numeric value)
//   TabView      a tab strip over pages; only the current page is shown, so
//                Tab and screen readers skip the others

#include <ui_internal.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

namespace vexel::ui {

namespace {

vx_size ceil_size(vx_size s) { return vx_size{std::ceil(s.width), std::ceil(s.height)}; }

uint64_t next_image_id() {
    static std::atomic<uint64_t> counter{0x1A6E000000000000ULL}; // apart from glyph atlas and icon ids
    return ++counter;
}

// ---- ProgressBar -------------------------------------------------------------------

class ProgressBar final : public vx_widget {
  public:
    explicit ProgressBar(UiWindow *w) : vx_widget(VX_WIDGET_PROGRESS_BAR, w) {}
    uint32_t a11y_role() const override { return VX_A11Y_ROLE_PROGRESS_BAR; }
    bool measures() const override { return true; }
    vx_size measure(vx_size available) override {
        (void)available;
        return vx_size{200.0f, 8.0f};
    }
    bool has_value() const override { return true; }
    double get_value() const override { return value_; }
    void set_range(double min, double max, double step) override {
        (void)step;
        min_ = min;
        max_ = max;
        set_value(value_, false);
        invalidate();
        update_a11y();
    }
    void set_value(double v, bool from_user) override {
        (void)from_user;
        const double c = std::clamp(v, min_, max_);
        if (c == value_) {
            return;
        }
        value_ = c;
        invalidate();
        update_a11y();
        notify_value_binding();
        emit(VX_WIDGET_ON_CHANGE);
    }
    void paint(Painter &p) override {
        const Theme &t = theme();
        const vx_rect track{frame.x, frame.y + std::round((frame.height - 6.0f) * 0.5f), frame.width, 6.0f};
        p.round(track, 3.0f, mix(t.control_border, t.window_bg, 0.35f));
        const double span = max_ - min_;
        const float frac = span > 0.0 ? static_cast<float>((value_ - min_) / span) : 0.0f;
        if (frac > 0.0f) {
            p.round(vx_rect{track.x, track.y, std::max(6.0f, track.width * frac), track.height}, 3.0f,
                    is_enabled_in_tree() ? t.accent : t.text_disabled);
        }
    }
    void update_a11y() override {
        vx_widget::update_a11y();
        if (a11y == nullptr) {
            return;
        }
        vx_a11y_node_set_numeric_value(a11y, value_, min_, max_, 0.0);
        const double span = max_ - min_;
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.0f%%", span > 0.0 ? (value_ - min_) * 100.0 / span : 0.0);
        vx_a11y_node_set_value(a11y, buf);
    }

  private:
    double value_ = 0.0;
    double min_ = 0.0;
    double max_ = 100.0;
};

// ---- Tooltip -----------------------------------------------------------------------

class Tooltip final : public vx_widget {
  public:
    explicit Tooltip(UiWindow *w) : vx_widget(VX_WIDGET_TOOLTIP, w) { overlay = true; }
    ~Tooltip() override {
        if (parent != nullptr && parent->a11y != nullptr) {
            vx_a11y_node_set_description(parent->a11y, "");
        }
    }
    uint32_t a11y_role() const override { return VX_A11Y_ROLE_TOOLTIP; }
    void on_theme_changed() override { block_.reset(); }
    void text_changed(bool from_user) override {
        (void)from_user;
        if (parent != nullptr && parent->a11y != nullptr) {
            vx_a11y_node_set_description(parent->a11y, text.c_str());
        }
        if (open_) {
            window->damage(inset(frame, -12.0f, -12.0f));
            place();
        }
        update_a11y();
    }
    bool open(const vx_point *at) override {
        (void)at;
        if (text.empty() || parent == nullptr || !parent->placed || !parent->is_shown_in_tree()) {
            return false;
        }
        open_ = true;
        place();
        update_a11y();
        return true;
    }
    bool close() override {
        if (!open_) {
            return false;
        }
        open_ = false;
        window->damage(inset(frame, -12.0f, -12.0f));
        if (window->tooltip_shown == this) {
            window->tooltip_shown = nullptr;
        }
        update_a11y();
        return true;
    }
    bool is_open() const override { return open_; }
    vx_widget *hit_test(vx_point p) override {
        (void)p;
        return nullptr; // the pointer goes through to what is below
    }
    void paint(Painter &p) override { (void)p; }
    void paint_overlay(Painter &p) override {
        if (!open_ || empty(intersect(inset(frame, -12.0f, -12.0f), p.damage))) {
            return;
        }
        const Theme &t = theme();
        const float r = std::max(4.0f, t.control_radius);
        p.shadow(frame, r, 6.0f, vx_point{0.0f, 2.0f}, t.shadow);
        p.bordered(frame, r, t.surface, t.surface_border);
        const vx_color saved = p.bg;
        p.bg = t.surface;
        p.text(block_, vx_point{frame.x + 8.0f, frame.y + 5.0f}, t.text, &frame);
        p.bg = saved;
    }

  private:
    void place() {
        block_.update(text_context(), font(0.93f), text, 320.0f);
        const vx_size s = ceil_size(block_.size());
        const float w = s.width + 16.0f;
        const float h = s.height + 10.0f;
        const vx_rect &pf = parent->frame;
        float x = pf.x;
        float y = pf.y + pf.height + 6.0f;
        if (y + h > window->height - 4.0f) {
            y = pf.y - h - 6.0f; // no room below: above the widget
        }
        x = std::clamp(x, 4.0f, std::max(4.0f, window->width - w - 4.0f));
        y = std::max(y, window->titlebar_height() + 2.0f);
        frame = vx_rect{std::round(x), std::round(y), w, h};
        visible = frame;
        placed = true;
        window->damage(inset(frame, -12.0f, -12.0f));
        if (a11y != nullptr) {
            vx_a11y_node_set_bounds(a11y, &frame);
        }
    }
    bool open_ = false;
    TextBlock block_;
};

// ---- Image -------------------------------------------------------------------------

class Image final : public vx_widget {
  public:
    explicit Image(UiWindow *w) : vx_widget(VX_WIDGET_IMAGE, w) {}
    uint32_t a11y_role() const override { return VX_A11Y_ROLE_IMAGE; }
    bool measures() const override { return true; }
    vx_size measure(vx_size available) override {
        (void)available;
        return vx_size{static_cast<float>(width_), static_cast<float>(height_)};
    }
    void text_changed(bool from_user) override {
        (void)from_user;
        update_a11y(); // alternative text only: nothing to draw or measure
    }

    vx_result set_pixels(int32_t w, int32_t h, int32_t stride, const void *pixels, bool premultiplied) {
        std::vector<uint8_t> next;
        try {
            next.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4U);
        } catch (const std::bad_alloc &) {
            return VX_ERROR_OUT_OF_MEMORY;
        }
        const auto *src = static_cast<const uint8_t *>(pixels);
        for (int32_t y = 0; y < h; ++y) {
            const uint8_t *row = src + static_cast<size_t>(y) * static_cast<size_t>(stride);
            uint8_t *out = next.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4U;
            for (int32_t x = 0; x < w; ++x) {
                const uint8_t *px = row + static_cast<size_t>(x) * 4U;
                const uint32_t a = px[3];
                for (int c = 0; c < 3; ++c) {
                    out[x * 4 + c] = premultiplied ? std::min<uint8_t>(px[c], static_cast<uint8_t>(a))
                                                   : static_cast<uint8_t>((px[c] * a + 127U) / 255U);
                }
                out[x * 4 + 3] = static_cast<uint8_t>(a);
            }
        }
        const bool size_changed = w != width_ || h != height_;
        source_ = std::move(next);
        width_ = w;
        height_ = h;
        ++source_version_;
        if (size_changed) {
            relayout();
        } else {
            invalidate();
        }
        return VX_OK;
    }
    vx_result set_fit(uint32_t fit) {
        if (fit != fit_) {
            fit_ = fit;
            ++source_version_;
            invalidate();
        }
        return VX_OK;
    }

    void paint(Painter &p) override {
        if (width_ <= 0 || height_ <= 0 || empty(visible)) {
            return;
        }
        const vx_rect dst = fitted();
        const vx_rect shown_part = intersect(dst, visible);
        if (empty(shown_part)) {
            return;
        }
        // Physical pixels of the visible part of the image.
        const auto px0 = static_cast<int32_t>(std::lround(shown_part.x * p.scale));
        const auto py0 = static_cast<int32_t>(std::lround(shown_part.y * p.scale));
        const auto px1 = static_cast<int32_t>(std::lround((shown_part.x + shown_part.width) * p.scale));
        const auto py1 = static_cast<int32_t>(std::lround((shown_part.y + shown_part.height) * p.scale));
        const int32_t cw = px1 - px0;
        const int32_t ch = py1 - py0;
        if (cw <= 0 || ch <= 0) {
            return;
        }
        // Where the visible part starts inside the whole scaled image.
        const float sx = dst.width * p.scale / static_cast<float>(width_);  // physical per source pixel
        const float sy = dst.height * p.scale / static_cast<float>(height_);
        const float ox = static_cast<float>(px0) - dst.x * p.scale;
        const float oy = static_cast<float>(py0) - dst.y * p.scale;
        if (cache_version_ != source_version_ || cw != cache_w_ || ch != cache_h_ || ox != cache_ox_ ||
            oy != cache_oy_ || sx != cache_sx_ || sy != cache_sy_) {
            if (!resample(cw, ch, ox, oy, sx, sy)) {
                return;
            }
        }
        vx_image_quad q{};
        q.dst_x = px0 + static_cast<int32_t>(std::lround(p.offset.x * p.scale));
        q.dst_y = py0 + static_cast<int32_t>(std::lround(p.offset.y * p.scale));
        q.width = cw;
        q.height = ch;
        vx_canvas_draw_image_quads(p.canvas, &view_, &q, 1,
                                   p.ink(vx_color{1.0f, 1.0f, 1.0f, is_enabled_in_tree() ? 1.0f : 0.5f}));
    }

  private:
    // The image's rectangle in window coordinates for the fit mode.
    vx_rect fitted() const {
        const float iw = static_cast<float>(width_);
        const float ih = static_cast<float>(height_);
        switch (fit_) {
        case VX_IMAGE_FIT_STRETCH:
            return frame;
        case VX_IMAGE_FIT_NONE:
            return vx_rect{std::round(frame.x + (frame.width - iw) * 0.5f),
                           std::round(frame.y + (frame.height - ih) * 0.5f), iw, ih};
        default: {
            const float kx = frame.width / iw;
            const float ky = frame.height / ih;
            const float k = fit_ == VX_IMAGE_FIT_COVER ? std::max(kx, ky) : std::min(kx, ky);
            const float w = iw * k;
            const float h = ih * k;
            return vx_rect{frame.x + (frame.width - w) * 0.5f, frame.y + (frame.height - h) * 0.5f, w, h};
        }
        }
    }

    // Box filter when shrinking, bilinear when enlarging. Both are
    // separable: the source ranges (or taps) of every column and row are
    // computed once, and the box filter sums rows first, then columns, so a
    // resample costs about one pass over the source plus one over the result.
    bool resample(int32_t cw, int32_t ch, float ox, float oy, float sx, float sy) {
        try {
            cache_.assign(static_cast<size_t>(cw) * static_cast<size_t>(ch) * 4U, 0);
        } catch (const std::bad_alloc &) {
            return false;
        }
        const uint8_t *src = source_.data();
        const auto row_of = [&](int32_t y) {
            return src + static_cast<size_t>(std::clamp(y, 0, height_ - 1)) * static_cast<size_t>(width_) * 4U;
        };
        try {
            if (sx < 1.0f || sy < 1.0f) {
                // Average every source pixel the destination pixel covers.
                std::vector<int32_t> cx0(static_cast<size_t>(cw));
                std::vector<int32_t> cx1(static_cast<size_t>(cw));
                for (int32_t x = 0; x < cw; ++x) {
                    const float fx0 = (static_cast<float>(x) + ox) / sx;
                    const float fx1 = (static_cast<float>(x) + 1.0f + ox) / sx;
                    const auto x0 = static_cast<int32_t>(std::floor(fx0));
                    cx0[static_cast<size_t>(x)] = x0;
                    cx1[static_cast<size_t>(x)] = std::max(x0 + 1, static_cast<int32_t>(std::ceil(fx1)));
                }
                // Horizontal sums of one source row, per destination column.
                std::vector<uint32_t> acc(static_cast<size_t>(cw) * 4U);
                for (int32_t y = 0; y < ch; ++y) {
                    const float fy0 = (static_cast<float>(y) + oy) / sy;
                    const float fy1 = (static_cast<float>(y) + 1.0f + oy) / sy;
                    const auto y0 = static_cast<int32_t>(std::floor(fy0));
                    const auto y1 = std::max(y0 + 1, static_cast<int32_t>(std::ceil(fy1)));
                    std::fill(acc.begin(), acc.end(), 0U);
                    for (int32_t yy = y0; yy < y1; ++yy) {
                        const uint8_t *row = row_of(yy);
                        for (int32_t x = 0; x < cw; ++x) {
                            uint32_t r = 0;
                            uint32_t g = 0;
                            uint32_t bl = 0;
                            uint32_t al = 0;
                            for (int32_t xx = cx0[static_cast<size_t>(x)]; xx < cx1[static_cast<size_t>(x)]; ++xx) {
                                const uint8_t *px = row + static_cast<size_t>(std::clamp(xx, 0, width_ - 1)) * 4U;
                                r += px[0];
                                g += px[1];
                                bl += px[2];
                                al += px[3];
                            }
                            uint32_t *o = &acc[static_cast<size_t>(x) * 4U];
                            o[0] += r;
                            o[1] += g;
                            o[2] += bl;
                            o[3] += al;
                        }
                    }
                    uint8_t *out = cache_.data() + static_cast<size_t>(y) * static_cast<size_t>(cw) * 4U;
                    for (int32_t x = 0; x < cw; ++x) {
                        const auto n = static_cast<uint32_t>(cx1[static_cast<size_t>(x)] - cx0[static_cast<size_t>(x)]) *
                                       static_cast<uint32_t>(y1 - y0);
                        for (size_t c = 0; c < 4; ++c) {
                            const uint32_t v = acc[static_cast<size_t>(x) * 4U + c];
                            out[static_cast<size_t>(x) * 4U + c] = static_cast<uint8_t>(std::min(255U, (v + n / 2U) / n));
                        }
                    }
                }
            } else {
                std::vector<int32_t> ix(static_cast<size_t>(cw));
                std::vector<float> tx(static_cast<size_t>(cw));
                for (int32_t x = 0; x < cw; ++x) {
                    const float c = (static_cast<float>(x) + 0.5f + ox) / sx - 0.5f;
                    const auto i = static_cast<int32_t>(std::floor(c));
                    ix[static_cast<size_t>(x)] = i;
                    tx[static_cast<size_t>(x)] = c - static_cast<float>(i);
                }
                for (int32_t y = 0; y < ch; ++y) {
                    const float c = (static_cast<float>(y) + 0.5f + oy) / sy - 0.5f;
                    const auto iy = static_cast<int32_t>(std::floor(c));
                    const float ty = c - static_cast<float>(iy);
                    const uint8_t *top = row_of(iy);
                    const uint8_t *bottom = row_of(iy + 1);
                    uint8_t *out = cache_.data() + static_cast<size_t>(y) * static_cast<size_t>(cw) * 4U;
                    for (int32_t x = 0; x < cw; ++x) {
                        const int32_t i = ix[static_cast<size_t>(x)];
                        const float t = tx[static_cast<size_t>(x)];
                        const size_t a0 = static_cast<size_t>(std::clamp(i, 0, width_ - 1)) * 4U;
                        const size_t a1 = static_cast<size_t>(std::clamp(i + 1, 0, width_ - 1)) * 4U;
                        for (size_t k = 0; k < 4; ++k) {
                            const float t0 = static_cast<float>(top[a0 + k]) * (1.0f - t) + static_cast<float>(top[a1 + k]) * t;
                            const float b0 =
                                static_cast<float>(bottom[a0 + k]) * (1.0f - t) + static_cast<float>(bottom[a1 + k]) * t;
                            out[static_cast<size_t>(x) * 4U + k] =
                                static_cast<uint8_t>(std::clamp(t0 * (1.0f - ty) + b0 * ty + 0.5f, 0.0f, 255.0f));
                        }
                    }
                }
            }
        } catch (const std::bad_alloc &) {
            return false;
        }
        cache_version_ = source_version_;
        cache_w_ = cw;
        cache_h_ = ch;
        cache_ox_ = ox;
        cache_oy_ = oy;
        cache_sx_ = sx;
        cache_sy_ = sy;
        view_ = vx_image_view{};
        view_.struct_size = sizeof(view_);
        view_.format = VX_PIXEL_RGBA8_PREMUL;
        view_.width = cw;
        view_.height = ch;
        view_.stride = cw * 4;
        view_.pixels = cache_.data();
        view_.id = next_image_id(); // a new texture for GPU renderers
        view_.version = 1;
        view_.dirty_base_version = 0;
        view_.dirty = vx_irect{0, 0, cw, ch};
        return true;
    }

    std::vector<uint8_t> source_; // premultiplied RGBA8
    int32_t width_ = 0;
    int32_t height_ = 0;
    uint32_t fit_ = VX_IMAGE_FIT_CONTAIN;
    uint64_t source_version_ = 1;
    std::vector<uint8_t> cache_; // the visible part, at the display scale
    uint64_t cache_version_ = 0;
    int32_t cache_w_ = 0;
    int32_t cache_h_ = 0;
    float cache_ox_ = 0.0f;
    float cache_oy_ = 0.0f;
    float cache_sx_ = 0.0f;
    float cache_sy_ = 0.0f;
    vx_image_view view_{};
};

// ---- Splitter -----------------------------------------------------------------------

constexpr float kDivider = 6.0f;
constexpr float kMinPane = 24.0f;

class Splitter final : public vx_widget {
  public:
    explicit Splitter(UiWindow *w) : vx_widget(VX_WIDGET_SPLITTER, w) {
        vx_layout_node *n = nullptr;
        if (vx_layout_node_create(&n) == VX_OK) {
            content_.reset(n);
        }
    }
    ~Splitter() override {
        // Children's layout nodes live under content_: destroy them first.
        while (!children.empty()) {
            children.pop_back();
        }
        if (divider_ != nullptr) {
            window->unregister_node(divider_);
            vx_a11y_node_remove(divider_);
        }
    }
    vx_layout_node *content_node() override { return content_.get(); }
    uint32_t a11y_role() const override { return VX_A11Y_ROLE_GROUP; }
    bool focusable() const override { return true; }
    bool clips_children() const override { return true; }
    void default_style(vx_layout_style &st) override {
        st.width = vx_dimension{100.0f, VX_UNIT_PERCENT};
        st.height = vx_dimension{240.0f, VX_UNIT_POINTS};
        st.flex_shrink = 1.0f;
    }

    bool has_value() const override { return true; }
    double get_value() const override {
        if (pos_ < 0.0f) {
            return static_cast<double>(std::round(span() * 0.5f));
        }
        return placed && span() > 0.0f ? static_cast<double>(std::round(clamp_pos(pos_))) : static_cast<double>(pos_);
    }
    void set_value(double v, bool from_user) override {
        (void)from_user;
        if (!std::isfinite(v)) {
            return;
        }
        move_to(static_cast<float>(v));
    }

    vx_result set_vertical(bool vertical) {
        if (vertical != vertical_) {
            vertical_ = vertical;
            relayout();
            update_a11y();
        }
        return VX_OK;
    }

    void placed_self(vx_point &offset) override {
        offset = vx_point{0.0f, 0.0f};
        if (!content_) {
            return;
        }
        const float total = span();
        const float first = std::round(clamp_pos(pos_ < 0.0f ? total * 0.5f : pos_));
        vx_layout_style cs{};
        vx_layout_style_init(&cs);
        cs.direction = vertical_ ? VX_FLEX_COLUMN : VX_FLEX_ROW;
        cs.align_items = VX_ALIGN_STRETCH;
        cs.column_gap = vertical_ ? 0.0f : kDivider;
        cs.row_gap = vertical_ ? kDivider : 0.0f;
        cs.width = vx_dimension{frame.width, VX_UNIT_POINTS};
        cs.height = vx_dimension{frame.height, VX_UNIT_POINTS};
        vx_layout_node_set_style(content_.get(), &cs);
        size_t pane = 0;
        for (auto &c : children) {
            if (c->overlay) {
                continue;
            }
            vx_layout_style st{};
            vx_layout_node_get_style(c->node, &st);
            const bool first_pane = pane == 0;
            const vx_dimension basis = first_pane ? vx_dimension{first, VX_UNIT_POINTS}
                                                  : vx_dimension{0.0f, VX_UNIT_POINTS};
            const float grow = first_pane ? 0.0f : 1.0f;
            const uint32_t display = pane < 2 && c->shown ? static_cast<uint32_t>(VX_DISPLAY_FLEX)
                                                          : static_cast<uint32_t>(VX_DISPLAY_NONE);
            if (st.flex_basis.value != basis.value || st.flex_basis.unit != basis.unit || st.flex_grow != grow ||
                st.flex_shrink != (first_pane ? 0.0f : 1.0f) || st.display != display) {
                st.flex_basis = basis;
                st.flex_grow = grow;
                st.flex_shrink = first_pane ? 0.0f : 1.0f;
                st.display = display;
                if (vertical_) {
                    st.height = vx_dimension{0.0f, VX_UNIT_AUTO};
                } else {
                    st.width = vx_dimension{0.0f, VX_UNIT_AUTO};
                }
                vx_layout_node_set_style(c->node, &st);
            }
            ++pane;
        }
        vx_layout_compute(content_.get(), vx_size{frame.width, frame.height});
        shown_pos_ = first;
        update_divider_node();
    }

    vx_widget *hit_test(vx_point p) override {
        if (!shown || !contains(visible, p)) {
            return nullptr;
        }
        if (contains(inset(divider_rect(), vertical_ ? 0.0f : -2.0f, vertical_ ? -2.0f : 0.0f), p)) {
            return this;
        }
        return vx_widget::hit_test(p);
    }
    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != VX_MOUSE_LEFT ||
            !contains(inset(divider_rect(), vertical_ ? 0.0f : -2.0f, vertical_ ? -2.0f : 0.0f), e.pos)) {
            return false;
        }
        dragging_ = true;
        grab_ = (vertical_ ? e.pos.y - frame.y : e.pos.x - frame.x) - shown_pos_;
        invalidate(divider_rect());
        return true;
    }
    void on_mouse_drag(const MouseEvent &e) override {
        if (dragging_) {
            move_to((vertical_ ? e.pos.y - frame.y : e.pos.x - frame.x) - grab_);
        }
    }
    void on_mouse_up(const MouseEvent &e) override {
        (void)e;
        dragging_ = false;
        invalidate(inset(divider_rect(), -4.0f, -4.0f));
    }
    void on_hover(bool inside) override {
        hovered = inside;
        invalidate(inset(divider_rect(), -4.0f, -4.0f));
    }

    bool on_key(const vx_event_key &k) override {
        if ((k.modifiers & (VX_MOD_CTRL | VX_MOD_ALT | VX_MOD_SUPER)) != 0U) {
            return false;
        }
        const float step = (k.modifiers & VX_MOD_SHIFT) != 0U ? 1.0f : 10.0f;
        switch (k.keycode) {
        case VX_KEY_LEFT:
        case VX_KEY_UP:
            move_to(shown_pos_ - step);
            return true;
        case VX_KEY_RIGHT:
        case VX_KEY_DOWN:
            move_to(shown_pos_ + step);
            return true;
        case VX_KEY_HOME:
            move_to(0.0f);
            return true;
        case VX_KEY_END:
            move_to(span());
            return true;
        case VX_KEY_ENTER:
        case VX_KEY_KP_ENTER:
            // Collapse the first pane, or bring it back.
            if (shown_pos_ > kMinPane + 0.5f) {
                restore_ = shown_pos_;
                move_to(0.0f);
            } else {
                move_to(restore_ > 0.0f ? restore_ : span() * 0.5f);
            }
            return true;
        default:
            return false;
        }
    }

    void paint(Painter &p) override {
        const Theme &t = theme();
        const vx_rect d = divider_rect();
        const bool hot = (hovered || dragging_) && is_enabled_in_tree();
        const bool focused = has_focus() && window->focus_visible;
        if (focused) {
            p.focus_ring(inset(d, vertical_ ? 2.0f : 0.0f, vertical_ ? 0.0f : 2.0f), 2.0f);
        }
        const vx_rect line = vertical_ ? vx_rect{d.x, d.y + std::floor(d.height * 0.5f), d.width, 1.0f}
                                       : vx_rect{d.x + std::floor(d.width * 0.5f), d.y, 1.0f, d.height};
        p.fill(line, hot || has_focus() ? t.accent : t.surface_border);
        // Grip: three dots in the middle.
        const vx_point c{d.x + d.width * 0.5f, d.y + d.height * 0.5f};
        for (int i = -1; i <= 1; ++i) {
            const float o = static_cast<float>(i) * 5.0f;
            const vx_rect dot = vertical_ ? vx_rect{c.x + o - 1.5f, c.y - 1.5f, 3.0f, 3.0f}
                                          : vx_rect{c.x - 1.5f, c.y + o - 1.5f, 3.0f, 3.0f};
            p.round(dot, 1.5f, hot ? t.accent : t.text_secondary);
        }
    }

    void update_a11y() override {
        vx_widget::update_a11y();
        if (a11y == nullptr) {
            return;
        }
        if (divider_ == nullptr && vx_a11y_node_add_child(a11y, VX_A11Y_ROLE_SPLITTER, &divider_) == VX_OK) {
            vx_a11y_node_add_action(divider_, VX_A11Y_ACTION_INCREMENT);
            vx_a11y_node_add_action(divider_, VX_A11Y_ACTION_DECREMENT);
            vx_a11y_node_add_action(divider_, VX_A11Y_ACTION_SET_VALUE);
            window->register_node(this, divider_);
        }
        update_divider_node();
    }
    vx_a11y_node *a11y_focus_node() override { return divider_ != nullptr ? divider_ : a11y; }
    bool owns_a11y_node(vx_a11y_node_id id) const override {
        return vx_widget::owns_a11y_node(id) || (divider_ != nullptr && vx_a11y_node_get_id(divider_) == id);
    }
    bool on_a11y_action(const A11yAction &a) override {
        if (!is_enabled_in_tree()) {
            return false;
        }
        switch (a.action) {
        case VX_A11Y_ACTION_INCREMENT:
            move_to(shown_pos_ + 10.0f);
            return true;
        case VX_A11Y_ACTION_DECREMENT:
            move_to(shown_pos_ - 10.0f);
            return true;
        case VX_A11Y_ACTION_SET_VALUE: {
            char *end = nullptr;
            const double v = std::strtod(a.value.c_str(), &end);
            if (end != a.value.c_str() && std::isfinite(v)) {
                move_to(static_cast<float>(v));
                return true;
            }
            return false;
        }
        case VX_A11Y_ACTION_FOCUS:
            if (can_focus()) {
                window->set_focus(this, true);
                return true;
            }
            return false;
        default:
            return vx_widget::on_a11y_action(a);
        }
    }

  private:
    float span() const { return std::max(0.0f, (vertical_ ? frame.height : frame.width) - kDivider); }
    float clamp_pos(float v) const {
        const float total = span();
        // A pane narrower than kMinPane snaps shut (collapse), else it keeps
        // at least kMinPane.
        if (v < kMinPane * 0.5f) {
            return 0.0f;
        }
        if (v > total - kMinPane * 0.5f) {
            return total;
        }
        return std::clamp(v, std::min(kMinPane, total), std::max(0.0f, total - kMinPane));
    }
    vx_rect divider_rect() const {
        return vertical_ ? vx_rect{frame.x, frame.y + shown_pos_, frame.width, kDivider}
                         : vx_rect{frame.x + shown_pos_, frame.y, kDivider, frame.height};
    }
    void move_to(float v) {
        // Before the first layout there is no size to clamp to: keep the
        // request (placed_self clamps it to the real size).
        const float c = placed && span() > 0.0f ? std::round(clamp_pos(v)) : std::round(std::max(0.0f, v));
        if (pos_ == c && shown_pos_ == c) {
            return;
        }
        pos_ = c;
        relayout();
        notify_value_binding();
        emit(VX_WIDGET_ON_CHANGE);
    }
    void update_divider_node() {
        if (divider_ == nullptr) {
            return;
        }
        vx_a11y_node_set_label(divider_, a11y_label().empty() ? "Splitter" : a11y_label().c_str());
        uint32_t st = VX_A11Y_STATE_FOCUSABLE;
        if (!is_enabled_in_tree()) {
            st |= VX_A11Y_STATE_DISABLED;
        }
        if (!is_shown_in_tree()) {
            st |= VX_A11Y_STATE_HIDDEN;
        }
        vx_a11y_node_set_state(divider_, st);
        vx_a11y_node_set_numeric_value(divider_, shown_pos_, 0.0, std::max(0.0f, span()), 1.0);
        char buf[48];
        std::snprintf(buf, sizeof(buf), "%.0f", static_cast<double>(shown_pos_));
        vx_a11y_node_set_value(divider_, buf);
        // A divider between panes side by side is itself vertical.
        vx_a11y_node_set_orientation(divider_, vertical_ ? VX_A11Y_ORIENTATION_HORIZONTAL
                                                         : VX_A11Y_ORIENTATION_VERTICAL);
        if (placed) {
            const vx_rect d = divider_rect();
            vx_a11y_node_set_bounds(divider_, &d);
        }
        window->a11y_dirty = true;
    }

    LayoutPtr content_;
    vx_a11y_node *divider_ = nullptr;
    bool vertical_ = false;
    bool dragging_ = false;
    float pos_ = -1.0f;      // requested size of the first pane; < 0: half
    float shown_pos_ = 0.0f; // after the last layout
    float grab_ = 0.0f;
    float restore_ = -1.0f;
};

// ---- TabView ------------------------------------------------------------------------

class TabPage final : public vx_widget {
  public:
    explicit TabPage(UiWindow *w) : vx_widget(VX_WIDGET_COLUMN, w) {}
    uint32_t a11y_role() const override { return VX_A11Y_ROLE_TAB_PANEL; }
    void default_style(vx_layout_style &st) override {
        st.padding = vx_edges{10.0f, 10.0f, 10.0f, 10.0f}; // room for focus rings and the divider
        st.flex_grow = 1.0f;
    }
    void text_changed(bool from_user) override {
        vx_widget::text_changed(from_user);
        if (parent != nullptr) {
            parent->items_changed(); // the tab's title
        }
    }
};

class TabView final : public vx_widget {
  public:
    explicit TabView(UiWindow *w) : vx_widget(VX_WIDGET_TAB_VIEW, w) {}
    ~TabView() override { drop_tab_nodes(); }
    uint32_t a11y_role() const override { return VX_A11Y_ROLE_GROUP; }
    bool focusable() const override { return !pages().empty(); }
    void default_style(vx_layout_style &st) override {
        st.direction = VX_FLEX_COLUMN;
        st.align_items = VX_ALIGN_STRETCH;
        st.align_self = VX_ALIGN_STRETCH;
    }
    void on_theme_changed() override {
        titles_.clear();
        vx_layout_style st{};
        vx_layout_node_get_style(node, &st);
        st.padding.top = strip_height() + 10.0f;
        vx_layout_node_set_style(node, &st);
    }

    bool has_value() const override { return true; }
    double get_value() const override { return static_cast<double>(selected_); }
    void set_value(double v, bool from_user) override {
        const std::vector<vx_widget *> ps = pages();
        long n = std::isfinite(v) ? std::lround(v) : -1;
        if (ps.empty()) {
            n = -1;
        } else {
            n = std::clamp(n, 0L, static_cast<long>(ps.size()) - 1);
        }
        if (n == selected_) {
            return;
        }
        // Focus inside the page that hides goes to the tab strip.
        bool focus_inside = false;
        for (vx_widget *f = window->focus; f != nullptr; f = f->parent) {
            if (f->parent == this && f != this) {
                focus_inside = true;
            }
        }
        selected_ = n;
        show_selected();
        if (focus_inside && can_focus()) {
            window->set_focus(this, window->focus_visible);
        }
        invalidate();
        update_a11y();
        if (has_focus()) {
            window->sync_a11y_focus();
        }
        notify_value_binding();
        emit(VX_WIDGET_ON_CHANGE);
        (void)from_user;
    }

    void page_added(vx_widget *page) {
        const std::vector<vx_widget *> ps = pages();
        if (selected_ < 0) {
            selected_ = 0;
        }
        vx_widget_set_visible(page, static_cast<long>(ps.size()) - 1 == selected_);
        items_changed();
    }
    void items_changed() override {
        titles_.clear();
        sync_tab_nodes();
        relayout();
    }

    void placed_self(vx_point &offset) override {
        (void)offset;
        const std::vector<vx_widget *> ps = pages();
        if (selected_ >= static_cast<long>(ps.size())) {
            selected_ = ps.empty() ? -1 : static_cast<long>(ps.size()) - 1; // a page was destroyed
            show_selected();
        }
        if (tab_nodes_.size() != ps.size()) {
            sync_tab_nodes();
        }
        update_tab_bounds();
    }

    bool on_key(const vx_event_key &k) override {
        const uint32_t mods = k.modifiers & kModMask;
        const long n = static_cast<long>(pages().size());
        if (n == 0) {
            return false;
        }
        if (mods == 0U) {
            switch (k.keycode) {
            case VX_KEY_LEFT:
                set_value(static_cast<double>((selected_ + n - 1) % n), true);
                return true;
            case VX_KEY_RIGHT:
                set_value(static_cast<double>((selected_ + 1) % n), true);
                return true;
            case VX_KEY_HOME:
                set_value(0.0, true);
                return true;
            case VX_KEY_END:
                set_value(static_cast<double>(n - 1), true);
                return true;
            default:
                break;
            }
        }
        return on_ancestor_key(k);
    }
    // Ctrl+Tab, Ctrl+Shift+Tab, Ctrl+PageDown, Ctrl+PageUp: from inside a page too.
    bool on_ancestor_key(const vx_event_key &k) override {
        const uint32_t mods = k.modifiers & kModMask;
        const long n = static_cast<long>(pages().size());
        if (n == 0 || (mods & VX_MOD_CTRL) == 0U || (mods & (VX_MOD_ALT | VX_MOD_SUPER)) != 0U) {
            return false;
        }
        const bool shift = (mods & VX_MOD_SHIFT) != 0U;
        if ((k.keycode == VX_KEY_TAB && !shift) || (k.keycode == VX_KEY_PAGE_DOWN && !shift)) {
            set_value(static_cast<double>((selected_ + 1) % n), true);
            return true;
        }
        if ((k.keycode == VX_KEY_TAB && shift) || (k.keycode == VX_KEY_PAGE_UP && !shift)) {
            set_value(static_cast<double>((selected_ + n - 1) % n), true);
            return true;
        }
        return false;
    }

    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != VX_MOUSE_LEFT) {
            return false;
        }
        const long i = tab_at(e.pos);
        if (i >= 0) {
            set_value(static_cast<double>(i), true);
        }
        return false;
    }
    void on_mouse_move(vx_point p) override {
        const long i = tab_at(p);
        if (i != hot_) {
            hot_ = i;
            invalidate(strip_rect());
        }
    }
    void on_hover(bool inside) override {
        if (!inside && hot_ >= 0) {
            hot_ = -1;
            invalidate(strip_rect());
        }
        hovered = inside;
    }

    void paint(Painter &p) override {
        const Theme &t = theme();
        const std::vector<vx_widget *> ps = pages();
        ensure_titles(ps);
        const vx_rect strip = strip_rect();
        p.fill(vx_rect{strip.x, strip.y + strip.height - 1.0f, strip.width, 1.0f}, t.surface_border);
        const std::vector<vx_rect> rects = tab_rects(ps);
        const vx_color saved = p.bg;
        for (size_t i = 0; i < ps.size(); ++i) {
            const vx_rect &r = rects[i];
            const bool sel = static_cast<long>(i) == selected_;
            p.bg = t.window_bg;
            if (sel && has_focus() && window->focus_visible) {
                p.focus_ring(inset(r, 2.0f, 3.0f), t.control_radius);
            }
            if (static_cast<long>(i) == hot_ && !sel && is_enabled_in_tree()) {
                p.round(inset(r, 1.0f, 3.0f), t.control_radius, t.control_hover);
                p.bg = t.control_hover;
            }
            const vx_size s = titles_[i].size();
            const vx_color fg = !is_enabled_in_tree() ? t.text_disabled : sel ? t.text : t.text_secondary;
            const vx_rect clip = intersect(r, visible);
            p.text(titles_[i], vx_point{r.x + (r.width - s.width) * 0.5f, r.y + std::round((r.height - s.height) * 0.5f)},
                   fg, &clip);
            if (sel) {
                p.round(vx_rect{r.x + 8.0f, r.y + r.height - 3.0f, r.width - 16.0f, 3.0f}, 1.5f,
                        is_enabled_in_tree() ? t.accent : t.text_disabled);
            }
        }
        p.bg = saved;
    }

    void update_a11y() override {
        vx_widget::update_a11y();
        if (a11y == nullptr) {
            return;
        }
        if (list_ == nullptr && vx_a11y_node_add_child(a11y, VX_A11Y_ROLE_TAB_LIST, &list_) == VX_OK) {
            vx_a11y_node_set_orientation(list_, VX_A11Y_ORIENTATION_HORIZONTAL);
            window->register_node(this, list_);
        }
        if (list_ != nullptr) {
            vx_a11y_node_set_label(list_, a11y_label().c_str());
        }
        update_tab_states();
    }
    vx_a11y_node *a11y_focus_node() override {
        if (selected_ >= 0 && static_cast<size_t>(selected_) < tab_nodes_.size()) {
            return tab_nodes_[static_cast<size_t>(selected_)];
        }
        return a11y;
    }
    bool owns_a11y_node(vx_a11y_node_id id) const override {
        if (vx_widget::owns_a11y_node(id) || (list_ != nullptr && vx_a11y_node_get_id(list_) == id)) {
            return true;
        }
        return std::any_of(tab_nodes_.begin(), tab_nodes_.end(),
                           [id](vx_a11y_node *n) { return vx_a11y_node_get_id(n) == id; });
    }
    bool on_a11y_action(const A11yAction &a) override {
        for (size_t i = 0; i < tab_nodes_.size(); ++i) {
            if (vx_a11y_node_get_id(tab_nodes_[i]) != a.target) {
                continue;
            }
            if (a.action == VX_A11Y_ACTION_CLICK && is_enabled_in_tree()) {
                set_value(static_cast<double>(i), true);
                return true;
            }
            if (a.action == VX_A11Y_ACTION_FOCUS && can_focus()) {
                set_value(static_cast<double>(i), true);
                window->set_focus(this, true);
                window->sync_a11y_focus();
                return true;
            }
            return false;
        }
        return vx_widget::on_a11y_action(a);
    }

  private:
    std::vector<vx_widget *> pages() const {
        std::vector<vx_widget *> out;
        for (const auto &c : children) {
            if (!c->overlay && c->a11y_role() == VX_A11Y_ROLE_TAB_PANEL) {
                out.push_back(c.get());
            }
        }
        return out;
    }
    float strip_height() const { return std::round(theme().font_size * 2.6f); }
    vx_rect strip_rect() const { return vx_rect{frame.x, frame.y, frame.width, strip_height()}; }
    void ensure_titles(const std::vector<vx_widget *> &ps) {
        if (titles_.size() != ps.size()) {
            titles_.clear();
            titles_.resize(ps.size());
        }
        for (size_t i = 0; i < ps.size(); ++i) {
            titles_[i].update(text_context(), font(), ps[i]->text, -1.0f);
        }
    }
    std::vector<vx_rect> tab_rects(const std::vector<vx_widget *> &ps) {
        ensure_titles(ps);
        std::vector<vx_rect> out;
        float x = frame.x;
        const float h = strip_height();
        for (size_t i = 0; i < ps.size(); ++i) {
            const float w = std::ceil(std::max(titles_[i].size().width + 28.0f, 64.0f));
            out.push_back(vx_rect{x, frame.y, w, h});
            x += w + 2.0f;
        }
        return out;
    }
    long tab_at(vx_point p) {
        const std::vector<vx_widget *> ps = pages();
        const std::vector<vx_rect> rects = tab_rects(ps);
        for (size_t i = 0; i < rects.size(); ++i) {
            if (contains(rects[i], p)) {
                return static_cast<long>(i);
            }
        }
        return -1;
    }
    void show_selected() {
        const std::vector<vx_widget *> ps = pages();
        for (size_t i = 0; i < ps.size(); ++i) {
            vx_widget_set_visible(ps[i], static_cast<long>(i) == selected_);
        }
    }
    void sync_tab_nodes() {
        if (list_ == nullptr) {
            return;
        }
        const std::vector<vx_widget *> ps = pages();
        while (tab_nodes_.size() > ps.size()) {
            window->unregister_node(tab_nodes_.back());
            vx_a11y_node_remove(tab_nodes_.back());
            tab_nodes_.pop_back();
        }
        while (tab_nodes_.size() < ps.size()) {
            vx_a11y_node *n = nullptr;
            if (vx_a11y_node_add_child(list_, VX_A11Y_ROLE_TAB, &n) != VX_OK) {
                break;
            }
            vx_a11y_node_add_action(n, VX_A11Y_ACTION_CLICK);
            tab_nodes_.push_back(n);
            window->register_node(this, n);
        }
        update_tab_states();
    }
    void update_tab_states() {
        const std::vector<vx_widget *> ps = pages();
        for (size_t i = 0; i < tab_nodes_.size() && i < ps.size(); ++i) {
            vx_a11y_node_set_label(tab_nodes_[i], ps[i]->text.c_str());
            uint32_t st = VX_A11Y_STATE_FOCUSABLE;
            if (static_cast<long>(i) == selected_) {
                st |= VX_A11Y_STATE_SELECTED;
            }
            if (!is_enabled_in_tree()) {
                st |= VX_A11Y_STATE_DISABLED;
            }
            if (!is_shown_in_tree()) {
                st |= VX_A11Y_STATE_HIDDEN;
            }
            vx_a11y_node_set_state(tab_nodes_[i], st);
            vx_a11y_node_set_position_in_set(tab_nodes_[i], static_cast<uint32_t>(i + 1),
                                             static_cast<uint32_t>(ps.size()));
        }
        update_tab_bounds();
        window->a11y_dirty = true;
    }
    void update_tab_bounds() {
        if (!placed || list_ == nullptr) {
            return;
        }
        const vx_rect strip = strip_rect();
        vx_a11y_node_set_bounds(list_, &strip);
        const std::vector<vx_widget *> ps = pages();
        const std::vector<vx_rect> rects = tab_rects(ps);
        for (size_t i = 0; i < tab_nodes_.size() && i < rects.size(); ++i) {
            vx_a11y_node_set_bounds(tab_nodes_[i], &rects[i]);
        }
    }
    void drop_tab_nodes() {
        for (vx_a11y_node *n : tab_nodes_) {
            window->unregister_node(n);
            vx_a11y_node_remove(n);
        }
        tab_nodes_.clear();
        if (list_ != nullptr) {
            window->unregister_node(list_);
            vx_a11y_node_remove(list_);
            list_ = nullptr;
        }
    }

    long selected_ = -1;
    long hot_ = -1;
    std::vector<TextBlock> titles_;
    vx_a11y_node *list_ = nullptr;
    std::vector<vx_a11y_node *> tab_nodes_;
};

} // namespace

std::unique_ptr<vx_widget> make_progress_bar(UiWindow *window) { return std::make_unique<ProgressBar>(window); }
std::unique_ptr<vx_widget> make_tooltip(UiWindow *window) { return std::make_unique<Tooltip>(window); }
std::unique_ptr<vx_widget> make_image(UiWindow *window) { return std::make_unique<Image>(window); }
std::unique_ptr<vx_widget> make_splitter(UiWindow *window) { return std::make_unique<Splitter>(window); }
std::unique_ptr<vx_widget> make_tab_view(UiWindow *window) { return std::make_unique<TabView>(window); }
std::unique_ptr<vx_widget> make_tab_page(UiWindow *window) { return std::make_unique<TabPage>(window); }

vx_result tab_view_add_page(vx_widget *tabs, const char *title, vx_widget **out_page) {
    std::unique_ptr<vx_widget> page;
    try {
        page = make_tab_page(tabs->window);
        page->text = title;
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    vx_widget *raw = nullptr;
    if (const vx_result r = attach_widget(tabs, std::move(page), &raw); r != VX_OK) {
        return r;
    }
    static_cast<TabView *>(tabs)->page_added(raw);
    if (out_page != nullptr) {
        *out_page = raw;
    }
    return VX_OK;
}

vx_result splitter_set_vertical(vx_widget *splitter, bool vertical) {
    return static_cast<Splitter *>(splitter)->set_vertical(vertical);
}

vx_result image_set_pixels(vx_widget *image, int32_t width, int32_t height, int32_t stride, const void *pixels,
                           bool premultiplied) {
    return static_cast<Image *>(image)->set_pixels(width, height, stride, pixels, premultiplied);
}

vx_result image_set_fit(vx_widget *image, uint32_t fit) { return static_cast<Image *>(image)->set_fit(fit); }

} // namespace vexel::ui
