// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2), Phase 6: ComboBox (editable, with autocomplete).
//
// The structure of a native editable combo box (Win32 COMBOBOX with an
// EDIT child, GTK GtkComboBox with entry): a COMBO_BOX node whose child is
// a real TextInput (caret, selection, clipboard, undo, IME all come from
// it) and, while the suggestions are open, a LIST_BOX of LIST_BOX_OPTIONs.
// The keyboard stays in the text field; the highlighted suggestion is
// reported to screen readers as the focused node (an active descendant),
// so typing and arrowing are both read. Suggestions are the items that
// start with (or contain) the text, ignoring case (ARIA autocomplete
// "list").

#include <ui_internal.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <new>

namespace miyov::ui {

namespace {

constexpr size_t kMaxRows = 8;
constexpr float kButton = 28.0f;

std::string fold(const std::string &s) {
    std::string out = s;
    for (char &c : out) {
        if (static_cast<unsigned char>(c) < 0x80U) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
    }
    return out;
}

void child_changed(mv_widget *w, uint32_t signal, void *userdata);

class ComboBox final : public mv_widget {
  public:
    explicit ComboBox(UiWindow *w) : mv_widget(MV_WIDGET_COMBO_BOX, w) {}
    ~ComboBox() override {
        if (open_) {
            window->close_overlay(this);
        }
        drop_options();
    }
    uint32_t a11y_role() const override { return MV_A11Y_ROLE_COMBO_BOX; }
    bool popup_in_self() const override { return true; }
    void default_style(mv_layout_style &st) override {
        st.direction = MV_FLEX_ROW;
        st.align_items = MV_ALIGN_STRETCH;
        st.padding = mv_edges{0.0f, 0.0f, kButton + 2.0f, 0.0f};
        st.min_width = mv_dimension{180.0f, MV_UNIT_POINTS};
    }
    void attached() override {
        std::unique_ptr<mv_widget> in = make_text_input(window);
        if (!in || attach_widget(this, std::move(in), &input_) != MV_OK) {
            input_ = nullptr;
            return;
        }
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_layout_node_get_style(input_->node, &st);
        st.flex_grow = 1.0f;
        st.flex_shrink = 1.0f;
        st.width = mv_dimension{0.0f, MV_UNIT_AUTO};
        st.min_width = mv_dimension{60.0f, MV_UNIT_POINTS};
        mv_layout_node_set_style(input_->node, &st);
        try {
            input_->connections.push_back(Connection{0xC0B0C0B0U, MV_WIDGET_EVENT_CHANGE, child_changed, this});
            input_->connections.push_back(Connection{0xC0B0C0B1U, MV_WIDGET_EVENT_SUBMIT, child_changed, this});
        } catch (const std::bad_alloc &) {
        }
        if (input_->a11y != nullptr) {
            mv_a11y_node_set_auto_complete(input_->a11y, MV_A11Y_AUTO_COMPLETE_LIST);
        }
        if (!text.empty()) {
            push_text_to_input();
        }
        update_a11y();
    }
    mv_widget *focus_proxy() override { return input_ != nullptr ? input_ : this; }

    // ---- text and value ----------------------------------------------------------
    void text_changed(bool from_user) override {
        (void)from_user;
        if (!syncing_) {
            push_text_to_input();
            refilter();
            update_value();
        }
        update_a11y();
    }
    bool has_value() const override { return true; }
    double get_value() const override { return static_cast<double>(value_); }
    void set_value(double v, bool from_user) override {
        const long i = std::isfinite(v) ? std::lround(v) : -1;
        if (i < 0 || i >= static_cast<long>(items.size())) {
            return; // the value follows the text; -1 by typing other text
        }
        choose_item(static_cast<size_t>(i), from_user);
    }
    void placeholder_changed() override {
        if (input_ != nullptr) { // it draws the hint
            mv_widget_set_placeholder(input_, placeholder.c_str());
        }
    }
    void items_changed() override {
        refilter();
        update_value();
        if (open_) {
            if (matches_.empty()) {
                close();
            } else {
                rebuild_options();
                window->damage(inset(popup_rect(), -16.0f, -16.0f));
            }
        }
        update_a11y();
    }
    void set_completion(uint32_t c) {
        completion_ = c;
        refilter();
        if (open_) {
            rebuild_options();
            window->damage(inset(popup_rect(), -16.0f, -16.0f));
        }
    }
    size_t suggestion_count() const { return matches_.size(); }

    // From the text field.
    void input_signal(uint32_t signal) {
        if (signal == MV_WIDGET_EVENT_SUBMIT) {
            if (open_) {
                close();
            }
            emit(MV_WIDGET_EVENT_SUBMIT);
            return;
        }
        if (syncing_ || input_ == nullptr) {
            return;
        }
        syncing_ = true;
        text = input_->text;
        syncing_ = false;
        filter_all_ = false;
        refilter();
        highlight_ = -1;
        if (input_->has_focus() && !matches_.empty() && !input_->text.empty()) {
            if (!open_) {
                open(nullptr);
            } else {
                rebuild_options();
                window->damage(inset(popup_rect(), -16.0f, -16.0f));
            }
        } else if (open_) {
            close();
        }
        update_value();
        notify_text_binding();
        emit(MV_WIDGET_EVENT_CHANGE);
        update_a11y();
    }

    // ---- popup -------------------------------------------------------------------
    bool open(const mv_point *at) override {
        (void)at;
        if (open_ || !is_enabled_in_tree() || !is_shown_in_tree()) {
            return open_;
        }
        if (matches_.empty()) {
            refilter();
        }
        if (matches_.empty()) {
            return false;
        }
        open_ = true;
        scroll_ = 0;
        window->hide_tooltip();
        window->open_overlay(this);
        rebuild_options();
        window->damage(inset(popup_rect(), -16.0f, -16.0f));
        update_a11y();
        window->sync_a11y_focus();
        return true;
    }
    bool close() override {
        if (!open_) {
            return false;
        }
        window->damage(inset(popup_rect(), -16.0f, -16.0f));
        open_ = false;
        filter_all_ = false;
        highlight_ = -1;
        hot_ = -1;
        window->close_overlay(this);
        drop_options();
        update_a11y();
        window->sync_a11y_focus();
        invalidate();
        return true;
    }
    bool is_open() const override { return open_; }

    // Keys reach the open popup first (it is the top overlay), then the
    // text field, then on_ancestor_key here.
    bool on_key(const mv_event_key &k) override {
        if (!open_) {
            return false;
        }
        const uint32_t mods = k.modifiers & kModMask;
        const long n = static_cast<long>(matches_.size());
        if (mods == MV_MOD_ALT && k.keycode == MV_KEY_UP) {
            if (highlight_ >= 0) {
                choose_match(highlight_);
            } else {
                close();
            }
            return true;
        }
        if (mods != 0U) {
            return false;
        }
        const long page = static_cast<long>(kMaxRows) - 1;
        switch (k.keycode) {
        case MV_KEY_DOWN:
            move_highlight(highlight_ < 0 ? 0 : std::min(n - 1, highlight_ + 1));
            return true;
        case MV_KEY_UP:
            move_highlight(highlight_ <= 0 ? -1 : highlight_ - 1);
            return true;
        case MV_KEY_PAGE_DOWN:
            move_highlight(std::min(n - 1, std::max(0L, highlight_) + page));
            return true;
        case MV_KEY_PAGE_UP:
            move_highlight(std::max(0L, highlight_ - page));
            return true;
        case MV_KEY_ENTER:
        case MV_KEY_KP_ENTER:
            if (highlight_ >= 0) {
                choose_match(highlight_);
                return true;
            }
            close();
            return false; // the text field submits
        case MV_KEY_ESCAPE:
        case MV_KEY_F4:
            close();
            return true;
        default:
            return false; // typing, caret keys, Tab
        }
    }
    bool on_ancestor_key(const mv_event_key &k) override {
        const uint32_t mods = k.modifiers & kModMask;
        if ((mods == MV_MOD_ALT && k.keycode == MV_KEY_DOWN) || (mods == 0U && k.keycode == MV_KEY_F4) ||
            (mods == 0U && k.keycode == MV_KEY_DOWN)) {
            if (completion_ != MV_COMBO_NONE && !(mods == 0U && k.keycode == MV_KEY_DOWN)) {
                filter_all_ = true; // the button and Alt+Down show every item
            }
            refilter();
            if (open(nullptr) && k.keycode == MV_KEY_DOWN && mods == 0U) {
                move_highlight(0);
            }
            return true;
        }
        return false;
    }

    mv_widget *hit_test(mv_point p) override {
        if (open_ && contains(popup_rect(), p)) {
            return this;
        }
        if (!shown || !contains(visible, p)) {
            return nullptr;
        }
        if (contains(button_rect(), p)) {
            return this;
        }
        return mv_widget::hit_test(p);
    }
    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != MV_MOUSE_LEFT) {
            return false;
        }
        if (open_ && contains(popup_rect(), e.pos)) {
            const long row = row_at(e.pos);
            if (row >= 0) {
                choose_match(row);
            }
            return false;
        }
        if (contains(button_rect(), e.pos)) {
            if (open_) {
                close();
            } else {
                filter_all_ = true;
                refilter();
                open(nullptr);
            }
            if (input_ != nullptr && input_->can_focus()) {
                window->set_focus(input_, false);
            }
        }
        return false;
    }
    void on_mouse_move(mv_point p) override {
        const long row = open_ ? row_at(p) : -1;
        if (row != hot_) {
            hot_ = row;
            window->damage(popup_rect());
        }
    }
    bool on_wheel(const mv_event_wheel &w, mv_point p) override {
        (void)p;
        if (!open_ || matches_.size() <= kMaxRows || w.delta_y == 0.0f) {
            return open_;
        }
        const long max_scroll = static_cast<long>(matches_.size() - kMaxRows);
        scroll_ = std::clamp(scroll_ - static_cast<long>(std::lround(w.delta_y * 3.0f)), 0L, max_scroll);
        sync_options();
        window->damage(popup_rect());
        return true;
    }

    void paint(Painter &p) override {
        const Theme &t = theme();
        const mv_rect b = button_rect();
        const bool on = is_enabled_in_tree();
        const mv_color fill = on && (hovered || open_) ? t.control_hover : t.control_bg;
        p.bordered(b, t.control_radius, fill, open_ ? t.accent : t.control_border);
        const mv_color saved = p.bg;
        p.bg = fill;
        p.icon(Icon::ChevronDown, mv_point{b.x + b.width * 0.5f, b.y + b.height * 0.5f},
               on ? t.text_secondary : t.text_disabled);
        p.bg = saved;
    }
    void paint_overlay(Painter &p) override {
        if (!open_) {
            return;
        }
        const Theme &t = theme();
        const mv_rect pr = popup_rect();
        if (empty(intersect(inset(pr, -16.0f, -16.0f), p.damage))) {
            return;
        }
        const float r = t.control_radius;
        p.shadow(pr, r, 6.0f, mv_point{0.0f, 3.0f}, t.shadow);
        p.bordered(pr, r, t.surface, t.surface_border);
        p.push_clip(inset(pr, 1.0f, 1.0f));
        const mv_color saved = p.bg;
        const float rh = row_height();
        const size_t first = static_cast<size_t>(scroll_);
        const size_t last = std::min(matches_.size(), first + kMaxRows);
        if (rows_.size() != matches_.size()) {
            rows_.clear();
            rows_.resize(matches_.size());
        }
        const std::string typed = fold(text);
        for (size_t i = first; i < last; ++i) {
            const mv_rect row{pr.x + 4.0f, pr.y + 4.0f + static_cast<float>(i - first) * rh, pr.width - 8.0f, rh};
            const bool hl = static_cast<long>(i) == highlight_;
            mv_color fg = t.text;
            p.bg = t.surface;
            if (hl) {
                p.round(row, r, t.selection);
                p.bg = t.selection;
                fg = t.selection_text;
            } else if (static_cast<long>(i) == hot_) {
                p.round(row, r, t.control_hover);
                p.bg = t.control_hover;
            }
            const std::string &item = items[matches_[i]];
            rows_[i].update(text_context(), font(), item, -1.0f);
            const mv_size s = rows_[i].size();
            const mv_rect clip = inset(row, 6.0f, 0.0f);
            p.text(rows_[i], mv_point{row.x + 10.0f, row.y + std::round((rh - s.height) * 0.5f)}, fg, &clip);
        }
        if (matches_.size() > kMaxRows) {
            const float track = pr.height - 8.0f;
            const float h = std::max(16.0f, track * static_cast<float>(kMaxRows) / static_cast<float>(matches_.size()));
            const float y = pr.y + 4.0f + (track - h) * static_cast<float>(scroll_) /
                                              static_cast<float>(matches_.size() - kMaxRows);
            p.round(mv_rect{pr.x + pr.width - 6.0f, y, 3.0f, h}, 1.5f, with_alpha(t.text_secondary, 0.5f));
        }
        (void)typed;
        p.bg = saved;
        p.pop_clip();
    }

    // ---- accessibility -------------------------------------------------------------
    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y == nullptr) {
            return;
        }
        mv_a11y_node_set_value(a11y, text.c_str());
        uint32_t st = mv_a11y_node_get_state(a11y) | MV_A11Y_STATE_EXPANDABLE;
        if (open_) {
            st |= MV_A11Y_STATE_EXPANDED;
        }
        mv_a11y_node_set_state(a11y, st);
        mv_a11y_node_set_auto_complete(a11y, MV_A11Y_AUTO_COMPLETE_LIST);
        mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_EXPAND);
        mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_COLLAPSE);
        mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_SET_VALUE);
        if (input_ != nullptr) {
            // The field is named like the combo box ("City, edit"), as its
            // own label: the field's update_a11y (when the combo box is
            // shown again after being hidden, say) keeps it.
            input_->has_label_override = true;
            input_->a11y_label_override = a11y_label();
            if (input_->a11y != nullptr) {
                mv_a11y_node_set_label(input_->a11y, input_->a11y_label_override.c_str());
            }
        }
        sync_options();
    }
    mv_a11y_node *a11y_active_descendant() override {
        if (open_ && highlight_ >= 0 && static_cast<size_t>(highlight_) < options_.size()) {
            return options_[static_cast<size_t>(highlight_)];
        }
        return nullptr;
    }
    bool owns_a11y_node(mv_a11y_node_id id) const override {
        if (mv_widget::owns_a11y_node(id) || (list_ != nullptr && mv_a11y_node_get_id(list_) == id)) {
            return true;
        }
        return option_of(id) >= 0;
    }
    bool on_a11y_action(const A11yAction &a) override {
        if (const long i = option_of(a.target); i >= 0) {
            if (a.action == MV_A11Y_ACTION_CLICK) {
                choose_match(i);
                return true;
            }
            if (a.action == MV_A11Y_ACTION_FOCUS || a.action == MV_A11Y_ACTION_SCROLL_INTO_VIEW) {
                move_highlight(i);
                return true;
            }
            return false;
        }
        switch (a.action) {
        case MV_A11Y_ACTION_EXPAND:
            filter_all_ = true;
            refilter();
            return open(nullptr);
        case MV_A11Y_ACTION_COLLAPSE:
            return close();
        case MV_A11Y_ACTION_SET_VALUE:
            mv_widget_set_text(this, a.value.c_str());
            emit(MV_WIDGET_EVENT_CHANGE);
            return true;
        case MV_A11Y_ACTION_FOCUS:
            if (input_ != nullptr && input_->can_focus()) {
                window->set_focus(input_, true);
                return true;
            }
            return false;
        default:
            return mv_widget::on_a11y_action(a);
        }
    }

  private:
    float row_height() const {
        mv_font_metrics m{};
        if (mv_font *f = font()) {
            mv_font_get_metrics(f, &m);
        }
        return std::round(std::max(m.line_height, theme().font_size * 1.2f) + 10.0f);
    }
    mv_rect button_rect() const {
        return mv_rect{frame.x + frame.width - kButton, frame.y, kButton, frame.height};
    }
    mv_rect popup_rect() const {
        const float rh = row_height();
        const size_t rows = std::min(matches_.size(), kMaxRows);
        const float h = static_cast<float>(rows) * rh + 8.0f;
        const float below = frame.y + frame.height + 4.0f;
        float y = below;
        if (below + h > window->height - 4.0f && frame.y - 4.0f - h >= window->titlebar_height()) {
            y = frame.y - 4.0f - h;
        }
        return mv_rect{frame.x, std::round(y), std::max(frame.width, 160.0f), h};
    }
    long row_at(mv_point p) const {
        const mv_rect pr = popup_rect();
        if (!contains(pr, p)) {
            return -1;
        }
        const long r = static_cast<long>(std::floor((p.y - pr.y - 4.0f) / row_height())) + scroll_;
        return r >= 0 && r < static_cast<long>(matches_.size()) ? r : -1;
    }
    void refilter() {
        matches_.clear();
        const std::string typed = fold(text);
        // filter_all_ (the button, Alt+Down, F4) lasts while the popup is
        // open, until the user types.
        const bool all = filter_all_ || completion_ == MV_COMBO_NONE || typed.empty();
        for (size_t i = 0; i < items.size(); ++i) {
            if (all) {
                matches_.push_back(i);
                continue;
            }
            const std::string item = fold(items[i]);
            const size_t at = item.find(typed);
            if ((completion_ == MV_COMBO_PREFIX && at == 0) || (completion_ == MV_COMBO_CONTAINS && at != std::string::npos)) {
                matches_.push_back(i);
            }
        }
        rows_.clear();
        if (highlight_ >= static_cast<long>(matches_.size())) {
            highlight_ = -1;
        }
    }
    void update_value() {
        long v = -1;
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i] == text) {
                v = static_cast<long>(i);
                break;
            }
        }
        if (v != value_) {
            value_ = v;
            notify_value_binding();
            model_view_changed(this); // a bound model's row follows the text
        }
    }
    void push_text_to_input() {
        if (input_ == nullptr || input_->text == text) {
            return;
        }
        syncing_ = true;
        mv_widget_set_text(input_, text.c_str());
        syncing_ = false;
    }
    void choose_match(long m) {
        if (m < 0 || static_cast<size_t>(m) >= matches_.size()) {
            return;
        }
        choose_item(matches_[static_cast<size_t>(m)], true);
    }
    void choose_item(size_t i, bool from_user) {
        (void)from_user;
        const bool was_open = open_;
        if (open_) {
            close();
        }
        const bool same = text == items[i];
        try {
            text = items[i];
        } catch (const std::bad_alloc &) {
            return;
        }
        push_text_to_input();
        refilter();
        update_value();
        update_a11y();
        if (!same || was_open) {
            notify_text_binding();
            emit(MV_WIDGET_EVENT_CHANGE);
        }
    }
    void move_highlight(long i) {
        highlight_ = i;
        if (highlight_ >= 0) {
            if (highlight_ < scroll_) {
                scroll_ = highlight_;
            } else if (highlight_ >= scroll_ + static_cast<long>(kMaxRows)) {
                scroll_ = highlight_ - static_cast<long>(kMaxRows) + 1;
            }
        }
        sync_options();
        window->damage(popup_rect());
        window->sync_a11y_focus();
    }
    void rebuild_options() {
        drop_options();
        if (a11y == nullptr || !open_) {
            return;
        }
        if (mv_a11y_node_add_child(a11y, MV_A11Y_ROLE_LIST_BOX, &list_) != MV_OK) {
            list_ = nullptr;
            return;
        }
        window->register_node(this, list_);
        mv_a11y_node_set_label(list_, a11y_label().c_str());
        for (size_t m = 0; m < matches_.size(); ++m) {
            mv_a11y_node *o = nullptr;
            if (mv_a11y_node_add_child(list_, MV_A11Y_ROLE_LIST_BOX_OPTION, &o) != MV_OK) {
                break;
            }
            try {
                options_.push_back(o);
            } catch (const std::bad_alloc &) {
                mv_a11y_node_remove(o);
                break;
            }
            mv_a11y_node_set_label(o, items[matches_[m]].c_str());
            mv_a11y_node_add_action(o, MV_A11Y_ACTION_CLICK);
            window->register_node(this, o);
        }
        sync_options();
    }
    void sync_options() {
        if (!open_ || list_ == nullptr) {
            return;
        }
        const mv_rect pr = popup_rect();
        mv_a11y_node_set_bounds(list_, &pr);
        const float rh = row_height();
        const auto total = static_cast<uint32_t>(options_.size());
        for (size_t i = 0; i < options_.size(); ++i) {
            uint32_t st = MV_A11Y_STATE_FOCUSABLE;
            if (static_cast<long>(i) == highlight_) {
                st |= MV_A11Y_STATE_SELECTED;
            }
            const long row = static_cast<long>(i) - scroll_;
            if (row < 0 || row >= static_cast<long>(kMaxRows)) {
                st |= MV_A11Y_STATE_HIDDEN;
            } else {
                const mv_rect b{pr.x + 4.0f, pr.y + 4.0f + static_cast<float>(row) * rh, pr.width - 8.0f, rh};
                mv_a11y_node_set_bounds(options_[i], &b);
            }
            mv_a11y_node_set_state(options_[i], st);
            mv_a11y_node_set_position_in_set(options_[i], static_cast<uint32_t>(i + 1), total);
        }
        window->a11y_dirty = true;
    }
    void drop_options() {
        for (mv_a11y_node *o : options_) {
            window->unregister_node(o);
        }
        options_.clear();
        if (list_ != nullptr) {
            window->unregister_node(list_);
            mv_a11y_node_remove(list_);
            list_ = nullptr;
            window->a11y_dirty = true;
        }
    }
    long option_of(mv_a11y_node_id id) const {
        for (size_t i = 0; i < options_.size(); ++i) {
            if (mv_a11y_node_get_id(options_[i]) == id) {
                return static_cast<long>(i);
            }
        }
        return -1;
    }

    mv_widget *input_ = nullptr; // child 0
    std::vector<size_t> matches_;
    std::vector<TextBlock> rows_;
    long highlight_ = -1;
    long hot_ = -1;
    long scroll_ = 0;
    long value_ = -1;
    uint32_t completion_ = MV_COMBO_PREFIX;
    bool open_ = false;
    bool syncing_ = false;
    bool filter_all_ = false;
    mv_a11y_node *list_ = nullptr;
    std::vector<mv_a11y_node *> options_;
};

void child_changed(mv_widget *w, uint32_t signal, void *userdata) {
    (void)w;
    static_cast<ComboBox *>(userdata)->input_signal(signal);
}

} // namespace

std::unique_ptr<mv_widget> make_combo_box(UiWindow *window) { return std::make_unique<ComboBox>(window); }

mv_result combo_box_set_completion(mv_widget *combo, uint32_t completion) {
    static_cast<ComboBox *>(combo)->set_completion(completion);
    return MV_OK;
}

size_t combo_box_suggestion_count(const mv_widget *combo) {
    return static_cast<const ComboBox *>(combo)->suggestion_count();
}

} // namespace miyov::ui

extern "C" {

mv_result mv_combo_box_set_completion(mv_widget *combo, uint32_t completion) {
    if (combo == nullptr || combo->kind != MV_WIDGET_COMBO_BOX || completion > MV_COMBO_NONE) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return miyov::ui::combo_box_set_completion(combo, completion);
}

size_t mv_combo_box_suggestion_count(const mv_widget *combo) {
    if (combo == nullptr || combo->kind != MV_WIDGET_COMBO_BOX) {
        return 0;
    }
    return miyov::ui::combo_box_suggestion_count(combo);
}

} // extern "C"
