// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2), Phase 6 widget pack 2: Toolbar, StatusBar, GroupBox,
// Card, Expander, Accordion, Hyperlink, Spinner and Separator. (Toast,
// ComboBox and Calendar have files of their own.)
//
//   Toolbar    a row with one Tab stop (a "roving" focus): arrows, Home and
//              End move between its items; published as TOOLBAR
//   StatusBar  its message is a polite live region (STATUS): screen readers
//              read changes without the focus moving
//   GroupBox   a frame with a caption; GROUP named by the caption
//   Card       a raised surface; GROUP named by its title
//   Expander   a header button (EXPANDABLE, EXPANDED) over a content column
//              that its children go into; the content slides in
//   Accordion  expanders of which at most one is open
//   Hyperlink  a LINK with its URL; opens it unless ON_ACTIVATE is handled
//   Spinner    a PROGRESS_BAR without a value and BUSY, animated by the
//              app's frame clock only while it is on screen
//   Separator  a SEPARATOR line, vertical in rows

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <new>

namespace miyov::ui {

namespace {

constexpr float kPi = 3.14159265358979f;

mv_size ceil_size(mv_size s) { return mv_size{std::ceil(s.width), std::ceil(s.height)}; }

mv_color ink(const mv_widget &w) { return w.is_enabled_in_tree() ? w.theme().text : w.theme().text_disabled; }

bool is_row(const mv_widget *w) {
    if (w == nullptr || w->node == nullptr) {
        return false;
    }
    mv_layout_style st{};
    st.struct_size = sizeof(st);
    mv_layout_node_get_style(w->node, &st);
    return st.direction == MV_FLEX_ROW || st.direction == MV_FLEX_ROW_REVERSE;
}

// ---- Toolbar ---------------------------------------------------------------------

class Toolbar final : public mv_widget {
  public:
    explicit Toolbar(UiWindow *w) : mv_widget(MV_WIDGET_TOOLBAR, w) {}
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_TOOLBAR; }
    void default_style(mv_layout_style &st) override {
        st.direction = MV_FLEX_ROW;
        st.align_items = MV_ALIGN_CENTER;
        st.align_self = MV_ALIGN_STRETCH;
        st.column_gap = 2.0f;
        st.padding = mv_edges{4.0f, 4.0f, 4.0f, 4.0f};
    }
    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y != nullptr) {
            mv_a11y_node_set_orientation(a11y, MV_A11Y_ORIENTATION_HORIZONTAL);
        }
    }
    void paint(Painter &p) override {
        const Theme &t = theme();
        p.fill(frame, t.surface);
        p.fill(mv_rect{frame.x, frame.y + frame.height - 1.0f, frame.width, 1.0f}, t.surface_border);
        p.bg = t.surface;
    }
    bool roving_focus() const override { return true; }
    void descendant_focused(mv_widget *w) override { current_ = w; }
    mv_widget *roving_current() const override { return current_; }
    void widget_forgotten(mv_widget *w) override {
        if (current_ == w) {
            current_ = nullptr;
        }
    }
    bool on_ancestor_key(const mv_event_key &k) override {
        if ((k.modifiers & kModMask) != 0U) {
            return false;
        }
        std::vector<mv_widget *> stops;
        for (auto &c : children) {
            if (!c->overlay) {
                window->collect_focusable(c.get(), stops);
            }
        }
        if (stops.empty()) {
            return false;
        }
        const auto it = std::find(stops.begin(), stops.end(), window->focus);
        const long n = static_cast<long>(stops.size());
        long i = it == stops.end() ? 0 : static_cast<long>(it - stops.begin());
        switch (k.keycode) {
        case MV_KEY_RIGHT:
        case MV_KEY_DOWN:
            i = (i + 1) % n;
            break;
        case MV_KEY_LEFT:
        case MV_KEY_UP:
            i = (i + n - 1) % n;
            break;
        case MV_KEY_HOME:
            i = 0;
            break;
        case MV_KEY_END:
            i = n - 1;
            break;
        default:
            return false;
        }
        window->set_focus(stops[static_cast<size_t>(i)], true);
        return true;
    }

  private:
    mv_widget *current_ = nullptr; // non-owning; cleared when it goes
};

// ---- StatusBar -------------------------------------------------------------------

class StatusBar final : public mv_widget {
  public:
    explicit StatusBar(UiWindow *w) : mv_widget(MV_WIDGET_STATUS_BAR, w) {}
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_STATUS; }
    void default_style(mv_layout_style &st) override {
        st.direction = MV_FLEX_ROW;
        st.align_items = MV_ALIGN_CENTER;
        st.align_self = MV_ALIGN_STRETCH;
        st.justify_content = MV_ALIGN_END;
        st.column_gap = 12.0f;
        st.padding = mv_edges{8.0f, 3.0f, 8.0f, 3.0f};
        st.min_height = mv_dimension{24.0f, MV_UNIT_POINTS};
    }
    void on_theme_changed() override {
        block_.reset();
        sync_padding();
    }
    void text_changed(bool from_user) override {
        (void)from_user;
        sync_padding();
        invalidate();
        update_a11y();
    }
    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y != nullptr) {
            mv_a11y_node_set_live(a11y, MV_A11Y_LIVE_POLITE);
            mv_a11y_node_set_value(a11y, text.c_str());
        }
    }
    void paint(Painter &p) override {
        const Theme &t = theme();
        p.fill(frame, t.surface);
        p.fill(mv_rect{frame.x, frame.y, frame.width, 1.0f}, t.surface_border);
        p.bg = t.surface;
        block_.update(text_context(), font(0.93f), text, -1.0f);
        const mv_size s = block_.size();
        const mv_rect clip = intersect(inset(frame, 8.0f, 0.0f), visible);
        p.text(block_, mv_point{frame.x + 8.0f, frame.y + std::round((frame.height - s.height) * 0.5f)},
               t.text_secondary, &clip);
    }

  private:
    // The message sits left of the fields: keep room for it.
    void sync_padding() {
        if (node == nullptr) {
            return;
        }
        block_.update(text_context(), font(0.93f), text, -1.0f);
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_layout_node_get_style(node, &st);
        const float want = text.empty() ? 8.0f : std::ceil(block_.size().width) + 24.0f;
        if (st.padding.left != want) {
            st.padding.left = want;
            mv_layout_node_set_style(node, &st);
            relayout();
        }
    }
    TextBlock block_;
};

// ---- GroupBox and Card ---------------------------------------------------------------

class Framed final : public mv_widget {
  public:
    Framed(uint32_t k, UiWindow *w) : mv_widget(k, w) {}
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_GROUP; }
    void default_style(mv_layout_style &st) override {
        st.direction = MV_FLEX_COLUMN;
        st.align_items = MV_ALIGN_START;
        st.row_gap = 8.0f;
        st.padding = kind == MV_WIDGET_CARD ? mv_edges{16.0f, 16.0f, 16.0f, 16.0f} : mv_edges{12.0f, 12.0f, 12.0f, 12.0f};
    }
    // A card's shadow: blur 8 (3 sigma = 24) moved down by 2.
    float paint_outset() const override { return kind == MV_WIDGET_CARD ? 27.0f : 4.0f; }
    void on_theme_changed() override {
        block_.reset();
        sync_padding();
    }
    void text_changed(bool from_user) override {
        (void)from_user;
        sync_padding();
        invalidate();
        update_a11y();
    }
    void paint(Painter &p) override {
        const Theme &t = theme();
        const bool card = kind == MV_WIDGET_CARD;
        const float r = card ? std::max(6.0f, t.control_radius + 2.0f) : std::max(4.0f, t.control_radius);
        block_.update(text_context(), font(1.0f, MV_FONT_WEIGHT_SEMIBOLD), text, -1.0f);
        const mv_size s = block_.size();
        if (card) {
            p.shadow(frame, r, 8.0f, mv_point{0.0f, 2.0f}, with_alpha(t.shadow, 0.6f));
            p.bordered(frame, r, t.surface, t.surface_border);
            p.bg = t.surface;
            if (!text.empty()) {
                p.text(block_, mv_point{frame.x + 16.0f, frame.y + std::max(0.0f, own_top_ - 2.0f)}, ink(*this), &visible);
            }
            return;
        }
        // The frame starts at the caption's middle; the caption interrupts it.
        const float top = text.empty() ? frame.y : frame.y + std::round(s.height * 0.5f);
        const mv_rect box{frame.x, top, frame.width, frame.height - (top - frame.y)};
        p.bordered(box, r, p.bg, t.control_border);
        if (!text.empty()) {
            const mv_rect gap{frame.x + 8.0f, frame.y, s.width + 8.0f, s.height};
            p.fill(gap, p.bg);
            p.text(block_, mv_point{frame.x + 12.0f, frame.y}, ink(*this), &visible);
        }
    }

  private:
    void sync_padding() {
        if (node == nullptr) {
            return;
        }
        block_.update(text_context(), font(1.0f, MV_FONT_WEIGHT_SEMIBOLD), text, -1.0f);
        const float caption = text.empty() ? 0.0f : std::ceil(block_.size().height);
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_layout_node_get_style(node, &st);
        if (st.padding.top != applied_top_) {
            own_top_ = st.padding.top; // set by the app
        }
        // The title goes above the content.
        const float title = text.empty() ? 0.0f : caption + (kind == MV_WIDGET_CARD ? 10.0f : -6.0f);
        const float want = std::max(0.0f, own_top_ + title);
        applied_top_ = want;
        if (st.padding.top != want) {
            st.padding.top = want;
            mv_layout_node_set_style(node, &st);
            relayout();
        }
    }
    TextBlock block_;
    float own_top_ = 0.0f;     // the padding above the content without a title
    float applied_top_ = -1.0f; // what sync_padding() made of it
};

// ---- Expander --------------------------------------------------------------------

class Expander final : public mv_widget {
  public:
    explicit Expander(UiWindow *w) : mv_widget(MV_WIDGET_EXPANDER, w) {}
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_BUTTON; }
    bool focusable() const override { return true; }
    void default_style(mv_layout_style &st) override {
        st.direction = MV_FLEX_COLUMN;
        st.align_items = MV_ALIGN_STRETCH;
        st.align_self = MV_ALIGN_STRETCH;
        st.padding = mv_edges{0.0f, header_height(), 0.0f, 0.0f};
    }
    void attached() override {
        // Children go into a content column below the header.
        std::unique_ptr<mv_widget> c = make_widget(MV_WIDGET_COLUMN, window);
        if (!c || attach_widget(this, std::move(c), &content_) != MV_OK) {
            content_ = nullptr;
            return;
        }
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_layout_node_get_style(content_->node, &st);
        st.padding = mv_edges{28.0f, 4.0f, 8.0f, 8.0f};
        mv_layout_node_set_style(content_->node, &st);
        mv_widget_set_transition(content_, MV_TRANSITION_SLIDE_DOWN, 160, MV_EASE_STANDARD);
        content_->shown = false; // collapsed (no transition on creation)
        st.display = MV_DISPLAY_NONE;
        mv_layout_node_set_style(content_->node, &st);
    }
    mv_widget *content_parent() override { return content_ != nullptr ? content_ : this; }
    void on_theme_changed() override {
        block_.reset();
        if (node != nullptr) {
            mv_layout_style st{};
            st.struct_size = sizeof(st);
            mv_layout_node_get_style(node, &st);
            st.padding.top = header_height();
            mv_layout_node_set_style(node, &st);
        }
    }
    void text_changed(bool from_user) override {
        (void)from_user;
        invalidate();
        update_a11y();
    }
    bool has_value() const override { return true; }
    double get_value() const override { return expanded_ ? 1.0 : 0.0; }
    void set_value(double v, bool from_user) override {
        const bool e = v != 0.0;
        if (e == expanded_) {
            return;
        }
        expanded_ = e;
        if (content_ != nullptr) {
            mv_widget_set_visible(content_, e);
        }
        invalidate();
        update_a11y();
        notify_value_binding();
        emit(MV_WIDGET_EVENT_CHANGE);
        if (e && parent != nullptr && parent->kind == MV_WIDGET_ACCORDION) {
            parent->child_expanded(this);
        }
        (void)from_user;
    }
    void activate() override { set_value(expanded_ ? 0.0 : 1.0, true); }
    bool on_key(const mv_event_key &k) override {
        if ((k.modifiers & kModMask) != 0U || k.repeat) {
            return false;
        }
        switch (k.keycode) {
        case MV_KEY_SPACE:
        case MV_KEY_ENTER:
        case MV_KEY_KP_ENTER:
            activate();
            return true;
        case MV_KEY_RIGHT:
            set_value(1.0, true);
            return true;
        case MV_KEY_LEFT:
            set_value(0.0, true);
            return true;
        default:
            return false;
        }
    }
    mv_widget *hit_test(mv_point p) override {
        if (!shown || !contains(visible, p)) {
            return nullptr;
        }
        if (contains(header(), p)) {
            return this;
        }
        return mv_widget::hit_test(p);
    }
    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != MV_MOUSE_LEFT || !contains(header(), e.pos)) {
            return false;
        }
        pressed = true;
        return true;
    }
    void on_mouse_up(const MouseEvent &e) override {
        pressed = false;
        if (contains(header(), e.pos)) {
            activate();
        }
    }
    void paint(Painter &p) override {
        const Theme &t = theme();
        const mv_rect h = header();
        const bool on = is_enabled_in_tree();
        if (has_focus() && window->focus_visible) {
            p.focus_ring(h, t.control_radius);
        }
        mv_color fill = hovered && on ? t.control_hover : t.control_bg;
        p.bordered(h, t.control_radius, fill, t.control_border);
        const mv_color saved = p.bg;
        p.bg = fill;
        p.icon(expanded_ ? Icon::ChevronDown : Icon::ChevronRight, mv_point{h.x + 14.0f, h.y + h.height * 0.5f},
               on ? t.text_secondary : t.text_disabled);
        block_.update(text_context(), font(1.0f, MV_FONT_WEIGHT_SEMIBOLD), text, -1.0f);
        const mv_size s = block_.size();
        const mv_rect clip = intersect(inset(h, 4.0f, 0.0f), visible);
        p.text(block_, mv_point{h.x + 28.0f, h.y + std::round((h.height - s.height) * 0.5f)}, ink(*this), &clip);
        p.bg = saved;
    }
    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y == nullptr) {
            return;
        }
        uint32_t st = mv_a11y_node_get_state(a11y) | MV_A11Y_STATE_EXPANDABLE;
        if (expanded_) {
            st |= MV_A11Y_STATE_EXPANDED;
        }
        mv_a11y_node_set_state(a11y, st);
        mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_CLICK);
        mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_EXPAND);
        mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_COLLAPSE);
        // The header's node is the button; its bounds are the header only.
        const mv_rect h = header();
        if (placed) {
            mv_a11y_node_set_bounds(a11y, &h);
        }
    }
    void placed_self(mv_point &offset) override {
        (void)offset;
        update_a11y();
    }
    bool on_a11y_action(const A11yAction &a) override {
        if (a.action == MV_A11Y_ACTION_EXPAND) {
            set_value(1.0, true);
            return true;
        }
        if (a.action == MV_A11Y_ACTION_COLLAPSE) {
            set_value(0.0, true);
            return true;
        }
        return mv_widget::on_a11y_action(a);
    }

  private:
    float header_height() const { return control_height() + 4.0f; }
    mv_rect header() const { return mv_rect{frame.x, frame.y, frame.width, header_height() - 4.0f}; }
    mv_widget *content_ = nullptr; // child 0, owned by children
    bool expanded_ = false;
    TextBlock block_;
};

// ---- Accordion -------------------------------------------------------------------

class Accordion final : public mv_widget {
  public:
    explicit Accordion(UiWindow *w) : mv_widget(MV_WIDGET_ACCORDION, w) {}
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_GROUP; }
    void default_style(mv_layout_style &st) override {
        st.direction = MV_FLEX_COLUMN;
        st.align_items = MV_ALIGN_STRETCH;
        st.align_self = MV_ALIGN_STRETCH;
        st.row_gap = 4.0f;
    }
    void child_expanded(mv_widget *expander) override {
        if (multiple) {
            return;
        }
        for (auto &c : children) {
            if (c.get() != expander && c->kind == MV_WIDGET_EXPANDER && c->get_value() != 0.0) {
                c->set_value(0.0, true);
            }
        }
    }
    bool on_ancestor_key(const mv_event_key &k) override {
        if ((k.modifiers & kModMask) != 0U || window->focus == nullptr || window->focus->parent != this ||
            window->focus->kind != MV_WIDGET_EXPANDER) {
            return false; // only between section headers
        }
        std::vector<mv_widget *> headers;
        for (auto &c : children) {
            if (c->kind == MV_WIDGET_EXPANDER && c->can_focus()) {
                headers.push_back(c.get());
            }
        }
        const auto it = std::find(headers.begin(), headers.end(), window->focus);
        if (it == headers.end()) {
            return false;
        }
        const long n = static_cast<long>(headers.size());
        long i = static_cast<long>(it - headers.begin());
        switch (k.keycode) {
        case MV_KEY_DOWN:
            i = (i + 1) % n;
            break;
        case MV_KEY_UP:
            i = (i + n - 1) % n;
            break;
        case MV_KEY_HOME:
            i = 0;
            break;
        case MV_KEY_END:
            i = n - 1;
            break;
        default:
            return false;
        }
        window->set_focus(headers[static_cast<size_t>(i)], true);
        return true;
    }
    bool multiple = false;
};

// ---- Hyperlink -------------------------------------------------------------------

class Hyperlink final : public mv_widget {
  public:
    explicit Hyperlink(UiWindow *w) : mv_widget(MV_WIDGET_HYPERLINK, w) {}
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_LINK; }
    bool focusable() const override { return true; }
    bool measures() const override { return true; }
    mv_size measure(mv_size available) override {
        (void)available;
        block_.update(text_context(), font(), text, -1.0f);
        const mv_size s = block_.size();
        return ceil_size(mv_size{s.width + 4.0f, s.height + 2.0f});
    }
    void on_theme_changed() override { block_.reset(); }
    void text_changed(bool from_user) override {
        (void)from_user;
        relayout();
        update_a11y();
    }
    void paint(Painter &p) override {
        const Theme &t = theme();
        if (has_focus() && window->focus_visible) {
            p.focus_ring(frame, 2.0f);
        }
        block_.update(text_context(), font(), text, -1.0f);
        const mv_color c = !is_enabled_in_tree() ? t.text_disabled : (visited_ && !hovered ? t.text_secondary : t.link);
        p.text(block_, mv_point{frame.x + 2.0f, frame.y + 1.0f}, c, &visible);
        // Underlined (thicker while hovered), as links are on every desktop.
        const float base = frame.y + 1.0f + block_.baseline() + 2.0f;
        p.fill(mv_rect{frame.x + 2.0f, std::round(base), block_.size().width, hovered ? 2.0f : 1.0f}, c);
    }
    bool on_key(const mv_event_key &k) override {
        if ((k.keycode == MV_KEY_ENTER || k.keycode == MV_KEY_KP_ENTER) && (k.modifiers & kModMask) == 0U &&
            !k.repeat) {
            activate();
            return true;
        }
        return false;
    }
    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != MV_MOUSE_LEFT) {
            return false;
        }
        pressed = true;
        return true;
    }
    void on_mouse_up(const MouseEvent &e) override {
        pressed = false;
        if (contains(visible, e.pos)) {
            activate();
        }
    }
    void activate() override {
        visited_ = true;
        invalidate();
        const bool handled = std::any_of(connections.begin(), connections.end(), [](const Connection &c) {
            return c.signal == MV_WIDGET_EVENT_ACTIVATE && c.fn != nullptr;
        });
        if (handled) {
            emit(MV_WIDGET_EVENT_ACTIVATE);
        } else if (!url.empty()) {
            mv_desktop_open_url(url.c_str());
        }
    }
    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y != nullptr) {
            mv_a11y_node_set_url(a11y, url.c_str());
            mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_CLICK);
        }
    }
    std::string url;

  private:
    bool visited_ = false;
    TextBlock block_;
};

// ---- Spinner ---------------------------------------------------------------------

void spinner_frame(mv_app *app, uint32_t id, double value, void *userdata);

class Spinner final : public mv_widget {
  public:
    explicit Spinner(UiWindow *w) : mv_widget(MV_WIDGET_SPINNER, w) {}
    ~Spinner() override { stop(); }
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_PROGRESS_BAR; }
    bool measures() const override { return true; }
    mv_size measure(mv_size available) override {
        (void)available;
        const float d = std::round(theme().font_size * 1.6f);
        return mv_size{d, d};
    }
    bool has_value() const override { return true; }
    double get_value() const override { return spinning_ ? 1.0 : 0.0; }
    void set_value(double v, bool from_user) override {
        (void)from_user;
        const bool s = v != 0.0;
        if (s == spinning_) {
            return;
        }
        spinning_ = s;
        if (!s) {
            stop();
        }
        invalidate();
        update_a11y();
        notify_value_binding();
        emit(MV_WIDGET_EVENT_CHANGE);
    }
    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y == nullptr) {
            return;
        }
        uint32_t st = mv_a11y_node_get_state(a11y);
        if (spinning_) {
            st |= MV_A11Y_STATE_BUSY;
        }
        mv_a11y_node_set_state(a11y, st);
        mv_a11y_node_set_value(a11y, spinning_ ? "Busy" : "");
    }
    void paint(Painter &p) override {
        const Theme &t = theme();
        const float d = std::min(frame.width, frame.height);
        const mv_point c{frame.x + frame.width * 0.5f, frame.y + frame.height * 0.5f};
        constexpr int kDots = 8;
        const float dot = std::max(2.0f, d * 0.16f);
        const float radius = d * 0.5f - dot * 0.5f - 1.0f;
        const bool moving = spinning_ && animations_enabled(app());
        for (int i = 0; i < kDots; ++i) {
            const float a = static_cast<float>(i) * 2.0f * kPi / kDots - kPi * 0.5f;
            // The lead dot is opaque; the trail fades behind it.
            float alpha = 0.25f;
            if (spinning_) {
                const float lead = moving ? static_cast<float>(phase_) * kDots : 0.0f;
                const float behind = std::fmod(lead - static_cast<float>(i) + kDots * 2.0f, static_cast<float>(kDots));
                alpha = 0.2f + 0.8f * std::max(0.0f, 1.0f - behind / (kDots * 0.75f));
            }
            const mv_rect r{c.x + std::cos(a) * radius - dot * 0.5f, c.y + std::sin(a) * radius - dot * 0.5f, dot, dot};
            p.round(r, dot * 0.5f, with_alpha(is_enabled_in_tree() ? t.accent : t.text_disabled, alpha));
        }
        // Spin only while painted: a hidden or scrolled-away spinner (its
        // tab not shown, a collapsed expander) stops its clock.
        if (moving && animation_ == 0) {
            mv_animation_desc ad{};
            ad.struct_size = sizeof(ad);
            ad.property = MV_ANIMATE_CALLBACK;
            ad.from = 0.0;
            ad.to = 1.0;
            ad.duration_ms = 900;
            ad.easing = MV_EASE_LINEAR;
            ad.repeat = MV_ANIMATION_REPEAT_FOREVER;
            ad.on_update = spinner_frame;
            ad.userdata = this;
            mv_animation_start(static_cast<mv_app *>(&app()), &ad, &animation_);
        }
    }
    void frame_tick(double v) {
        if (!spinning_ || !is_shown_in_tree() || empty(visible)) {
            stop();
            return;
        }
        phase_ = v;
        invalidate();
    }
    void stop() {
        if (animation_ != 0) {
            const uint32_t id = animation_;
            animation_ = 0;
            mv_animation_cancel(static_cast<mv_app *>(&app()), id, false);
        }
    }
    void animation_gone() { animation_ = 0; }

  private:
    bool spinning_ = true;
    double phase_ = 0.0;
    uint32_t animation_ = 0;
};

void spinner_frame(mv_app *app, uint32_t id, double value, void *userdata) {
    (void)app;
    auto *s = static_cast<Spinner *>(userdata);
    (void)id;
    s->frame_tick(value);
}

// ---- Separator -------------------------------------------------------------------

class Separator final : public mv_widget {
  public:
    explicit Separator(UiWindow *w) : mv_widget(MV_WIDGET_SEPARATOR, w) {}
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_SEPARATOR; }
    bool measures() const override { return true; }
    mv_size measure(mv_size available) override {
        (void)available;
        return vertical() ? mv_size{1.0f, 16.0f} : mv_size{16.0f, 1.0f};
    }
    void default_style(mv_layout_style &st) override { st.align_self = MV_ALIGN_STRETCH; }
    void attached() override {
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_layout_node_get_style(node, &st);
        st.margin = vertical() ? mv_edges{4.0f, 2.0f, 4.0f, 2.0f} : mv_edges{0.0f, 4.0f, 0.0f, 4.0f};
        mv_layout_node_set_style(node, &st);
        update_a11y();
    }
    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y != nullptr) {
            mv_a11y_node_set_orientation(a11y, vertical() ? MV_A11Y_ORIENTATION_VERTICAL : MV_A11Y_ORIENTATION_HORIZONTAL);
        }
    }
    void paint(Painter &p) override {
        const Theme &t = theme();
        if (vertical()) {
            p.fill(mv_rect{std::round(frame.x + frame.width * 0.5f - 0.5f), frame.y, 1.0f, frame.height}, t.control_border);
        } else {
            p.fill(mv_rect{frame.x, std::round(frame.y + frame.height * 0.5f - 0.5f), frame.width, 1.0f}, t.control_border);
        }
    }

  private:
    bool vertical() const { return is_row(parent); }
};

} // namespace

std::unique_ptr<mv_widget> make_pack2_widget(uint32_t kind, UiWindow *window) {
    switch (kind) {
    case MV_WIDGET_TOOLBAR:
        return std::make_unique<Toolbar>(window);
    case MV_WIDGET_STATUS_BAR:
        return std::make_unique<StatusBar>(window);
    case MV_WIDGET_GROUP_BOX:
    case MV_WIDGET_CARD:
        return std::make_unique<Framed>(kind, window);
    case MV_WIDGET_EXPANDER:
        return std::make_unique<Expander>(window);
    case MV_WIDGET_ACCORDION:
        return std::make_unique<Accordion>(window);
    case MV_WIDGET_HYPERLINK:
        return std::make_unique<Hyperlink>(window);
    case MV_WIDGET_SPINNER:
        return std::make_unique<Spinner>(window);
    case MV_WIDGET_SEPARATOR:
        return std::make_unique<Separator>(window);
    case MV_WIDGET_TOAST:
        return make_toast(window);
    case MV_WIDGET_COMBO_BOX:
        return make_combo_box(window);
    case MV_WIDGET_CALENDAR:
        return make_calendar(window);
    default:
        return nullptr;
    }
}

void spinner_animation_gone(mv_widget *w) {
    if (w != nullptr && w->kind == MV_WIDGET_SPINNER) {
        static_cast<Spinner *>(w)->animation_gone();
    }
}

} // namespace miyov::ui

extern "C" {

mv_result mv_accordion_add_section(mv_widget *accordion, const char *title_utf8, mv_widget **out_expander) {
    if (out_expander != nullptr) {
        *out_expander = nullptr;
    }
    if (accordion == nullptr || accordion->kind != MV_WIDGET_ACCORDION) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    mv_widget *e = nullptr;
    if (const mv_result r = mv_widget_create(accordion, MV_WIDGET_EXPANDER, &e); r != MV_OK) {
        return r;
    }
    if (const mv_result r = mv_widget_set_text(e, title_utf8); r != MV_OK) {
        mv_widget_destroy(e);
        return r;
    }
    if (out_expander != nullptr) {
        *out_expander = e;
    }
    return MV_OK;
}

mv_result mv_accordion_set_multiple(mv_widget *accordion, bool multiple) {
    if (accordion == nullptr || accordion->kind != MV_WIDGET_ACCORDION) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    static_cast<miyov::ui::Accordion *>(accordion)->multiple = multiple;
    return MV_OK;
}

mv_result mv_hyperlink_set_url(mv_widget *link, const char *url_utf8) {
    if (link == nullptr || link->kind != MV_WIDGET_HYPERLINK) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    auto *h = static_cast<miyov::ui::Hyperlink *>(link);
    try {
        h->url = url_utf8 != nullptr ? url_utf8 : "";
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    h->update_a11y();
    return MV_OK;
}

size_t mv_hyperlink_get_url(const mv_widget *link, char *buffer, size_t buffer_size) {
    if (link == nullptr || link->kind != MV_WIDGET_HYPERLINK) {
        return miyov::ui::copy_out(std::string(), buffer, buffer_size);
    }
    return miyov::ui::copy_out(static_cast<const miyov::ui::Hyperlink *>(link)->url, buffer, buffer_size);
}

} // extern "C"
