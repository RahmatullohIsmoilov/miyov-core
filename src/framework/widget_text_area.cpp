// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-ui (Layer 2), Phase 4 widget pack: TextArea, a multi-line editor.
//
//   layout      wraps at the widget's width; "\n" breaks paragraphs; a
//               vertical scroll bar appears when the text is taller
//   caret       bidi-aware Left/Right, Ctrl+Left/Right by word, Up/Down by
//               line, Home/End of the visual line, Ctrl+Home/End of the
//               text, Page Up/Down by a screenful; no blinking (idle budget)
//   selection   Shift+motion, Ctrl+A, mouse drag, double-click selects a word
//   clipboard   Ctrl+C/X/V, Ctrl+Insert, Shift+Insert, Shift+Delete
//   undo/redo   Ctrl+Z, Ctrl+Y and Ctrl+Shift+Z; typing coalesces per word
//   IME         text input is enabled while focused; the composition is
//               shown underlined at the caret, the candidate window follows it
//   keyboard    Enter inserts a line break; Tab and Shift+Tab still move
//               focus (WCAG 2.1.2: no keyboard trap)
//   a11y        MULTILINE_TEXT_INPUT with its value, one text run per visual
//               line (characters, positions, words), caret and selection,
//               SetValue and SetTextSelection

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <new>

namespace vexel::ui {

namespace {

constexpr float kPad = 8.0f;
constexpr size_t kMaxUndo = 200;

class TextArea final : public vx_widget {
  public:
    explicit TextArea(UiWindow *w) : vx_widget(VX_WIDGET_TEXT_AREA, w) {}
    ~TextArea() override {
        if (has_focus() && window->window != nullptr) {
            vx_window_set_text_input_enabled(window->window, false);
        }
    }

    uint32_t a11y_role() const override { return VX_A11Y_ROLE_MULTILINE_TEXT_INPUT; }
    bool focusable() const override { return true; }
    bool is_scroller() const override { return true; }
    void default_style(vx_layout_style &st) override {
        st.width = vx_dimension{360.0f, VX_UNIT_POINTS};
        st.height = vx_dimension{140.0f, VX_UNIT_POINTS};
        st.flex_shrink = 1.0f;
    }
    void on_theme_changed() override {
        display_.reset();
        placeholder_block_.reset();
    }

    void text_changed(bool from_user) override {
        if (!from_user) {
            text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
            caret_ = anchor_ = text.size();
            preedit_.clear();
            last_edit_ = Edit::None;
        }
        caret_ = std::min(caret_, text.size());
        anchor_ = std::min(anchor_, text.size());
        refresh_display();
        update_scroll_extent();
        invalidate();
        update_a11y();
        emit(VX_WIDGET_ON_CHANGE);
    }

    void placed_self(vx_point &offset) override {
        (void)offset;
        refresh_display();
        update_scroll_extent();
        if (has_focus()) {
            update_ime_rect();
        }
        update_text_runs();
    }

    // ---- painting -----------------------------------------------------------------

    void paint(Painter &p) override {
        const Theme &t = theme();
        const float r = t.control_radius;
        const bool focused = has_focus();
        const bool on = is_enabled_in_tree();
        if (focused && window->focus_visible) {
            p.focus_ring(frame, r);
        }
        const vx_color field = on ? t.surface : t.control_bg;
        p.bordered(frame, r, field, focused ? t.accent : t.control_border, focused ? 1.5f : 1.0f);
        const vx_rect clip = intersect(inset(frame, 2.0f, 2.0f), visible);
        if (empty(clip)) {
            return;
        }
        refresh_display();
        const vx_point o = origin();
        p.push_clip(clip);
        const vx_color saved = p.bg;
        p.bg = field;
        if (text.empty() && preedit_.empty() && !placeholder.empty()) {
            placeholder_block_.update(text_context(), font(), placeholder, text_width());
            p.text(placeholder_block_, o, t.text_secondary, &clip);
        }
        const size_t a = std::min(caret_, anchor_);
        const size_t b = std::max(caret_, anchor_);
        if (a != b && display_.layout() != nullptr) {
            size_t n = 0;
            vx_text_layout_selection_rects(display_.layout(), shown(a), shown(b), nullptr, 0, &n);
            std::vector<vx_rect> rects(n);
            if (n > 0 &&
                vx_text_layout_selection_rects(display_.layout(), shown(a), shown(b), rects.data(), n, &n) == VX_OK) {
                for (const vx_rect &sr : rects) {
                    const vx_rect rr{o.x + sr.x, o.y + sr.y, std::max(sr.width, 4.0f), sr.height};
                    if (!empty(intersect(rr, p.damage))) {
                        p.fill(rr, focused ? t.selection : mix(t.selection, t.control_border, 0.6f));
                    }
                }
            }
        }
        p.text(display_, o, on ? t.text : t.text_disabled, &clip);
        if (!preedit_.empty() && display_.layout() != nullptr) {
            vx_rect rects[16];
            size_t n = 0;
            const vx_result rr =
                vx_text_layout_selection_rects(display_.layout(), caret_, caret_ + preedit_.size(), rects, 16, &n);
            if (rr == VX_OK || rr == VX_ERROR_LIMIT_REACHED) {
                for (size_t i = 0; i < std::min<size_t>(n, 16); ++i) {
                    p.fill(vx_rect{o.x + rects[i].x, o.y + rects[i].y + rects[i].height - 1.0f, rects[i].width, 1.0f},
                           t.text);
                }
            }
        }
        if (focused && window->active && on) {
            const vx_rect c = caret_rect();
            p.fill(vx_rect{std::round(c.x * p.scale) / p.scale, c.y, std::max(1.0f, 1.0f / p.scale) * 1.5f,
                           c.height},
                   t.text);
        }
        p.bg = saved;
        p.pop_clip();
    }
    void paint_overlay(Painter &p) override { s_.paint(p, inset(frame, 1.0f, 1.0f), bar_hot_); }

    // ---- keyboard -------------------------------------------------------------------

    bool on_key(const vx_event_key &k) override {
        if (!preedit_.empty()) {
            return true; // the input method owns the keys while composing
        }
        const bool shift = (k.modifiers & VX_MOD_SHIFT) != 0U;
        const bool ctrl = (k.modifiers & VX_MOD_CTRL) != 0U;
        if ((k.modifiers & (VX_MOD_ALT | VX_MOD_SUPER)) != 0U) {
            return false;
        }
        switch (k.keycode) {
        case VX_KEY_LEFT:
            move(ctrl ? VX_CARET_PREV_WORD : VX_CARET_VISUAL_LEFT, shift);
            return true;
        case VX_KEY_RIGHT:
            move(ctrl ? VX_CARET_NEXT_WORD : VX_CARET_VISUAL_RIGHT, shift);
            return true;
        case VX_KEY_UP:
            if (ctrl) {
                scroll_to(s_.offset - line_height());
            } else {
                set_caret(motion(VX_CARET_LINE_UP), shift);
            }
            return true;
        case VX_KEY_DOWN:
            if (ctrl) {
                scroll_to(s_.offset + line_height());
            } else {
                set_caret(motion(VX_CARET_LINE_DOWN), shift);
            }
            return true;
        case VX_KEY_PAGE_UP:
        case VX_KEY_PAGE_DOWN: {
            const int lines = std::max(1, static_cast<int>(std::floor(s_.viewport / line_height())) - 1);
            size_t at = caret_;
            for (int i = 0; i < lines; ++i) {
                at = motion_from(at, k.keycode == VX_KEY_PAGE_UP ? VX_CARET_LINE_UP : VX_CARET_LINE_DOWN);
            }
            scroll_to(s_.offset + (k.keycode == VX_KEY_PAGE_UP ? -1.0f : 1.0f) * static_cast<float>(lines) *
                                      line_height());
            set_caret(at, shift);
            return true;
        }
        case VX_KEY_HOME:
            set_caret(ctrl ? 0 : motion(VX_CARET_LINE_START), shift);
            return true;
        case VX_KEY_END:
            set_caret(ctrl ? text.size() : motion(VX_CARET_LINE_END), shift);
            return true;
        case VX_KEY_BACKSPACE:
            if (!delete_selection()) {
                const size_t to = ctrl ? motion(VX_CARET_PREV_WORD) : prev_grapheme(caret_);
                erase(to, caret_, Edit::Delete);
            }
            return true;
        case VX_KEY_DELETE:
            if (shift && !ctrl) {
                cut();
                return true;
            }
            if (!delete_selection()) {
                const size_t to = ctrl ? motion(VX_CARET_NEXT_WORD) : next_grapheme(caret_);
                erase(caret_, to, Edit::Delete);
            }
            return true;
        case VX_KEY_INSERT:
            if (ctrl && !shift) {
                copy();
                return true;
            }
            if (shift && !ctrl) {
                paste();
                return true;
            }
            return false;
        case VX_KEY_ENTER:
        case VX_KEY_KP_ENTER:
            if (ctrl) {
                emit(VX_WIDGET_ON_SUBMIT); // Ctrl+Enter submits, Enter breaks the line
                return true;
            }
            insert("\n", Edit::None);
            last_edit_ = Edit::None;
            return true;
        default:
            break;
        }
        if (ctrl) {
            switch (k.keycode) {
            case VX_KEY_A:
                anchor_ = 0;
                caret_ = text.size();
                selection_changed();
                return true;
            case VX_KEY_C:
                copy();
                return true;
            case VX_KEY_X:
                cut();
                return true;
            case VX_KEY_V:
                paste();
                return true;
            case VX_KEY_Z:
                if (shift) {
                    redo();
                } else {
                    undo();
                }
                return true;
            case VX_KEY_Y:
                redo();
                return true;
            default:
                return false;
            }
        }
        return false;
    }

    bool on_text(const char *utf8) override {
        std::string in = utf8 != nullptr ? utf8 : "";
        in.erase(std::remove(in.begin(), in.end(), '\r'), in.end());
        in.erase(std::remove(in.begin(), in.end(), '\t'), in.end()); // Tab moves focus
        if (in.empty()) {
            return false;
        }
        const bool word_break = in == " " || in == "\n";
        insert(in, word_break ? Edit::None : Edit::Type);
        if (word_break) {
            last_edit_ = Edit::None;
        }
        return true;
    }

    void on_composition() override {
        char buf[512];
        int32_t cursor = -1;
        const size_t n = vx_window_get_ime_composition(window->window, buf, sizeof(buf), &cursor);
        std::string next(buf, std::min(n, sizeof(buf) - 1));
        if (next == preedit_ && cursor == preedit_cursor_) {
            return;
        }
        if (!next.empty() && caret_ != anchor_) {
            delete_selection();
        }
        preedit_ = std::move(next);
        preedit_cursor_ = cursor;
        refresh_display();
        update_scroll_extent();
        keep_caret_visible();
        invalidate();
        update_ime_rect();
    }

    // ---- mouse ----------------------------------------------------------------------

    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != VX_MOUSE_LEFT) {
            return false;
        }
        const vx_rect bar_frame = inset(frame, 1.0f, 1.0f);
        if (s_.over_bar(bar_frame, e.pos)) {
            const bool drag = s_.press(bar_frame, e.pos, std::max(line_height(), s_.viewport - line_height()));
            bar_drag_ = drag;
            scrolled();
            return drag;
        }
        const size_t at = hit(e.pos);
        if (e.clicks >= 2) {
            size_t a = at;
            size_t b = at;
            if (display_.layout() != nullptr) {
                vx_text_layout_move_caret(display_.layout(), std::min(at + 1, text.size()), VX_CARET_PREV_WORD, &a);
                vx_text_layout_move_caret(display_.layout(), a, VX_CARET_NEXT_WORD, &b);
            }
            anchor_ = std::min(a, text.size());
            caret_ = std::min(b, text.size());
            selection_changed();
            return true;
        }
        set_caret(at, (e.modifiers & VX_MOD_SHIFT) != 0U);
        return true;
    }
    void on_mouse_drag(const MouseEvent &e) override {
        if (bar_drag_) {
            const float before = s_.offset;
            s_.drag(inset(frame, 1.0f, 1.0f), e.pos.y);
            if (before != s_.offset) {
                scrolled();
            }
            return;
        }
        set_caret(hit(e.pos), true);
    }
    void on_mouse_up(const MouseEvent &e) override {
        (void)e;
        bar_drag_ = false;
        s_.dragging = false;
        invalidate();
    }
    void on_mouse_move(vx_point p) override {
        const bool hot = s_.over_bar(inset(frame, 1.0f, 1.0f), p);
        if (hot != bar_hot_) {
            bar_hot_ = hot;
            invalidate(vx_rect{frame.x + frame.width - kScrollBarHit, frame.y, kScrollBarHit, frame.height});
        }
    }
    bool on_wheel(const vx_event_wheel &w, vx_point p) override {
        (void)p;
        if (!s_.can_scroll() || w.delta_y == 0.0f) {
            return false;
        }
        scroll_to(s_.offset - w.delta_y * kWheelStep);
        return true;
    }

    void on_focus(bool focused) override {
        if (window->window != nullptr) {
            vx_window_set_text_input_enabled(window->window, focused);
        }
        if (focused) {
            update_ime_rect();
        } else {
            preedit_.clear();
            last_edit_ = Edit::None;
        }
        vx_widget::on_focus(focused);
    }

    // ---- accessibility ----------------------------------------------------------------

    void update_a11y() override {
        vx_widget::update_a11y();
        if (a11y == nullptr) {
            return;
        }
        vx_a11y_node_set_value(a11y, text.c_str());
        vx_a11y_node_add_action(a11y, VX_A11Y_ACTION_SET_VALUE);
        vx_a11y_node_add_action(a11y, VX_A11Y_ACTION_SET_TEXT_SELECTION);
        vx_a11y_node_add_action(a11y, VX_A11Y_ACTION_FOCUS);
        if (!placeholder.empty()) {
            vx_a11y_node_set_description(a11y, placeholder.c_str());
        }
        update_text_runs();
    }

    bool on_a11y_action(const A11yAction &a) override {
        if (a.action == VX_A11Y_ACTION_SET_VALUE && is_enabled_in_tree()) {
            push_undo();
            text = a.value;
            text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
            caret_ = anchor_ = text.size();
            changed();
            return true;
        }
        if (a.action == VX_A11Y_ACTION_SET_TEXT_SELECTION) {
            size_t an = 0;
            size_t fo = 0;
            if (!offset_of(a.anchor, an) || !offset_of(a.focus, fo)) {
                return false;
            }
            anchor_ = std::min(an, text.size());
            caret_ = std::min(fo, text.size());
            selection_changed();
            return true;
        }
        return vx_widget::on_a11y_action(a);
    }

    void scroll_to_show(const vx_rect &r) override {
        const float top = frame.y + 2.0f;
        const float bottom = frame.y + frame.height - 2.0f;
        if (r.y < top) {
            scroll_to(s_.offset - (top - r.y));
        } else if (r.y + r.height > bottom) {
            scroll_to(s_.offset + (r.y + r.height - bottom));
        }
    }

  private:
    enum class Edit { None, Type, Delete, Other };
    struct Snapshot {
        std::string text;
        size_t caret = 0;
        size_t anchor = 0;
    };
    struct RunMap {
        std::vector<size_t> chars; // start byte of each character, then the run's end
    };

    float text_width() const { return std::max(8.0f, frame.width - 2.0f * kPad - kScrollBarHit * 0.5f); }
    vx_point origin() const { return vx_point{frame.x + kPad, frame.y + kPad - s_.offset}; }
    float line_height() const {
        vx_font_metrics m{};
        if (vx_font *f = font()) {
            vx_font_get_metrics(f, &m);
        }
        return std::max(m.line_height, theme().font_size * 1.2f);
    }

    void refresh_display() {
        std::string shown_text = text;
        if (!preedit_.empty()) {
            shown_text.insert(std::min(caret_, shown_text.size()), preedit_);
        }
        display_.update(text_context(), font(), shown_text, text_width());
    }
    void update_scroll_extent() {
        s_.viewport = std::max(0.0f, frame.height - 2.0f * kPad);
        s_.content = std::max(display_.size().height, line_height());
        if (s_.clamp()) {
            invalidate();
        }
    }
    size_t shown(size_t offset) const { return offset > caret_ ? offset + preedit_.size() : offset; }
    size_t shown_caret() const {
        if (preedit_.empty()) {
            return caret_;
        }
        return caret_ + static_cast<size_t>(preedit_cursor_ >= 0 ? preedit_cursor_ : static_cast<int32_t>(preedit_.size()));
    }

    vx_rect caret_rect() {
        refresh_display();
        vx_rect r{0.0f, 0.0f, 0.0f, line_height()};
        if (display_.layout() != nullptr) {
            vx_text_layout_caret_rect(display_.layout(), shown_caret(), &r);
        }
        const vx_point o = origin();
        return vx_rect{o.x + r.x, o.y + r.y, 1.0f, std::max(1.0f, r.height)};
    }

    void keep_caret_visible() {
        const vx_rect c = caret_rect();
        const float top = frame.y + kPad;
        const float bottom = frame.y + frame.height - kPad;
        if (c.y < top) {
            scroll_to(s_.offset - (top - c.y));
        } else if (c.y + c.height > bottom) {
            scroll_to(s_.offset + (c.y + c.height - bottom));
        }
    }
    void scroll_to(float y) {
        const float before = s_.offset;
        s_.offset = y;
        s_.clamp();
        if (s_.offset != before) {
            scrolled();
        }
    }
    void scrolled() {
        invalidate();
        update_ime_rect();
        update_text_runs();
    }

    void update_ime_rect() {
        if (window->window == nullptr || !has_focus()) {
            return;
        }
        const vx_rect c = caret_rect();
        vx_window_set_text_input_rect(window->window, &c);
    }

    size_t hit(vx_point p) {
        refresh_display();
        size_t out = 0;
        if (display_.layout() != nullptr) {
            const vx_point o = origin();
            vx_text_layout_hit_test(display_.layout(), vx_point{p.x - o.x, p.y - o.y}, &out);
        }
        return std::min(out, text.size());
    }
    size_t motion_from(size_t at, uint32_t m) {
        refresh_display();
        size_t out = at;
        if (display_.layout() != nullptr) {
            vx_text_layout_move_caret(display_.layout(), at, m, &out);
        }
        return std::min(out, text.size());
    }
    size_t motion(uint32_t m) { return motion_from(caret_, m); }
    size_t prev_grapheme(size_t at) const { return vx_utf8_prev_grapheme(text.data(), text.size(), at); }
    size_t next_grapheme(size_t at) const { return vx_utf8_next_grapheme(text.data(), text.size(), at); }

    void move(uint32_t m, bool extend) {
        if (!extend && caret_ != anchor_ && (m == VX_CARET_VISUAL_LEFT || m == VX_CARET_VISUAL_RIGHT)) {
            const size_t edge = m == VX_CARET_VISUAL_LEFT ? std::min(caret_, anchor_) : std::max(caret_, anchor_);
            set_caret(edge, false);
            return;
        }
        set_caret(motion(m), extend);
    }
    void set_caret(size_t at, bool extend) {
        caret_ = std::min(at, text.size());
        if (!extend) {
            anchor_ = caret_;
        }
        last_edit_ = Edit::None;
        selection_changed();
    }
    void selection_changed() {
        keep_caret_visible();
        update_ime_rect();
        invalidate();
        update_text_selection();
    }

    void push_undo() {
        try {
            undo_.push_back(Snapshot{text, caret_, anchor_});
            if (undo_.size() > kMaxUndo) {
                undo_.erase(undo_.begin());
            }
            redo_.clear();
        } catch (const std::bad_alloc &) {
        }
    }
    void changed() {
        refresh_display();
        update_scroll_extent();
        keep_caret_visible();
        update_ime_rect();
        invalidate();
        update_a11y();
        notify_text_binding();
        emit(VX_WIDGET_ON_CHANGE);
    }
    void insert(const std::string &s, Edit edit) {
        if (edit == Edit::None || edit != last_edit_ || caret_ != anchor_) {
            push_undo();
        }
        const size_t a = std::min(caret_, anchor_);
        const size_t b = std::max(caret_, anchor_);
        text.replace(a, b - a, s);
        caret_ = anchor_ = a + s.size();
        last_edit_ = edit;
        changed();
    }
    void erase(size_t from, size_t to, Edit edit) {
        if (from >= to) {
            return;
        }
        if (edit != last_edit_) {
            push_undo();
        }
        text.erase(from, to - from);
        caret_ = anchor_ = from;
        last_edit_ = edit;
        changed();
    }
    bool delete_selection() {
        if (caret_ == anchor_) {
            return false;
        }
        last_edit_ = Edit::Other;
        push_undo();
        const size_t a = std::min(caret_, anchor_);
        const size_t b = std::max(caret_, anchor_);
        text.erase(a, b - a);
        caret_ = anchor_ = a;
        changed();
        return true;
    }
    void copy() {
        if (caret_ == anchor_ || window->window == nullptr) {
            return;
        }
        const size_t a = std::min(caret_, anchor_);
        const size_t b = std::max(caret_, anchor_);
        vx_clipboard_set_text(window->window, text.data() + a, b - a);
    }
    void cut() {
        if (caret_ == anchor_) {
            return;
        }
        copy();
        delete_selection();
    }
    void paste() {
        if (window->window == nullptr) {
            return;
        }
        std::string buf(64 * 1024, '\0');
        size_t n = vx_clipboard_get_text(window->window, buf.data(), buf.size());
        if (n >= buf.size()) {
            buf.assign(n + 1, '\0');
            n = vx_clipboard_get_text(window->window, buf.data(), buf.size());
        }
        buf.resize(std::min(n, buf.size() - 1));
        buf.erase(std::remove(buf.begin(), buf.end(), '\r'), buf.end()); // CRLF from Windows apps
        if (!buf.empty()) {
            last_edit_ = Edit::None;
            insert(buf, Edit::Other);
            last_edit_ = Edit::None;
        }
    }
    void restore(std::vector<Snapshot> &from, std::vector<Snapshot> &to) {
        if (from.empty()) {
            return;
        }
        try {
            to.push_back(Snapshot{text, caret_, anchor_});
        } catch (const std::bad_alloc &) {
            return;
        }
        Snapshot s = std::move(from.back());
        from.pop_back();
        text = std::move(s.text);
        caret_ = std::min(s.caret, text.size());
        anchor_ = std::min(s.anchor, text.size());
        last_edit_ = Edit::None;
        changed();
    }
    void undo() { restore(undo_, redo_); }
    void redo() { restore(redo_, undo_); }

    // ---- a11y text runs: one per visual line ------------------------------------------

    bool char_box(size_t g0, size_t g1, vx_rect &out) const {
        vx_rect rects[4];
        size_t n = 0;
        const vx_result r = vx_text_layout_selection_rects(display_.layout(), g0, g1, rects, 4, &n);
        if ((r != VX_OK && r != VX_ERROR_LIMIT_REACHED) || n == 0) {
            return false;
        }
        n = std::min<size_t>(n, 4);
        float x0 = rects[0].x;
        float x1 = rects[0].x + rects[0].width;
        for (size_t i = 1; i < n; ++i) {
            x0 = std::min(x0, rects[i].x);
            x1 = std::max(x1, rects[i].x + rects[i].width);
        }
        const vx_point o = origin();
        out = vx_rect{o.x + x0, o.y + rects[0].y, x1 - x0, rects[0].height};
        return true;
    }

    void update_text_runs() {
        if (a11y == nullptr) {
            return;
        }
        refresh_display();
        if (!preedit_.empty() || display_.layout() == nullptr) {
            return; // while composing the layout holds the preedit too
        }
        if (runs_layout_ == display_.layout() && runs_text_ == text && same_rect(runs_frame_, frame) &&
            runs_scroll_ == s_.offset) {
            update_text_selection();
            return;
        }
        runs_layout_ = display_.layout();
        runs_text_ = text;
        runs_frame_ = frame;
        runs_scroll_ = s_.offset;
        const vx_text_layout *layout = display_.layout();
        std::vector<vx_text_line> lines;
        for (uint32_t i = 0;; ++i) {
            vx_text_line l{};
            if (vx_text_layout_get_line(layout, i, &l) != VX_OK) {
                break;
            }
            lines.push_back(l);
        }
        if (lines.empty()) {
            vx_text_line l{};
            l.height = line_height();
            lines.push_back(l);
        }
        struct Built {
            vx_a11y_text_run run{};
            std::vector<uint8_t> lengths;
            std::vector<float> positions;
            std::vector<float> widths;
            std::vector<uint8_t> words;
        };
        std::vector<Built> built;
        runs_.clear();
        const vx_point o = origin();
        for (size_t li = 0; li < lines.size(); ++li) {
            const vx_text_line &line = lines[li];
            const size_t begin = li == 0 ? 0 : std::min(line.byte_start, text.size());
            const size_t end = li + 1 < lines.size() ? std::min(lines[li + 1].byte_start, text.size()) : text.size();
            const bool rtl = line.direction == VX_TEXT_DIRECTION_RTL;
            std::vector<size_t> starts;
            for (size_t g = begin; g < end;) {
                const size_t next = std::min(std::max(next_grapheme(g), g + 1), end);
                for (size_t c = g; c < next;) {
                    starts.push_back(c);
                    size_t stop = std::min(next, c + 255);
                    while (stop < next && (static_cast<unsigned char>(text[stop]) & 0xC0U) == 0x80U) {
                        --stop;
                    }
                    c = stop;
                }
                g = next;
            }
            size_t k = 0;
            do {
                const size_t count = std::min<size_t>(starts.size() - k, 255);
                RunMap map;
                Built b;
                std::vector<vx_rect> boxes;
                float x0 = 0.0f;
                float x1 = 0.0f;
                bool any = false;
                for (size_t c = k; c < k + count; ++c) {
                    const size_t c0 = starts[c];
                    const size_t c1 = c + 1 < starts.size() ? starts[c + 1] : end;
                    vx_rect box{};
                    if (text[c0] == '\n' || !char_box(c0, c1, box)) {
                        const float edge = o.x + (rtl ? line.x : line.x + line.width);
                        box = vx_rect{edge, line.y + o.y, 0.0f, line.height};
                    }
                    if (!any || box.x < x0) {
                        x0 = box.x;
                    }
                    if (!any || box.x + box.width > x1) {
                        x1 = box.x + box.width;
                    }
                    any = true;
                    boxes.push_back(box);
                    map.chars.push_back(c0);
                    b.lengths.push_back(static_cast<uint8_t>(c1 - c0));
                    const auto first = static_cast<unsigned char>(text[c0]);
                    const bool space = first == ' ' || first == '\t' || first == '\n';
                    const bool prev_space = c == k || text[starts[c - 1]] == ' ' || text[starts[c - 1]] == '\t';
                    if (!space && prev_space) {
                        b.words.push_back(static_cast<uint8_t>(c - k));
                    }
                }
                if (!any) {
                    x0 = o.x + line.x;
                    x1 = x0 + line.width;
                }
                map.chars.push_back(k + count < starts.size() ? starts[k + count] : end);
                for (const vx_rect &box : boxes) {
                    b.positions.push_back(rtl ? x1 - (box.x + box.width) : box.x - x0);
                    b.widths.push_back(box.width);
                }
                const size_t run_begin = count > 0 ? starts[k] : begin;
                b.run.struct_size = sizeof(vx_a11y_text_run);
                b.run.direction = rtl ? VX_A11Y_TEXT_RTL : VX_A11Y_TEXT_LTR;
                b.run.text_length = map.chars.back() - run_begin;
                b.run.bounds = vx_rect{x0, line.y + o.y, std::max(1.0f, x1 - x0), line.height};
                b.run.char_count = static_cast<uint32_t>(count);
                b.run.word_count = static_cast<uint32_t>(b.words.size());
                if (count == 0) {
                    map.chars.front() = run_begin;
                }
                runs_.push_back(std::move(map));
                built.push_back(std::move(b));
                k += count;
            } while (k < starts.size());
        }
        std::vector<vx_a11y_text_run> runs;
        runs.reserve(built.size());
        for (size_t i = 0; i < built.size(); ++i) {
            Built &b = built[i];
            b.run.text_utf8 = text.data() + runs_[i].chars.front();
            b.run.char_lengths = b.lengths.empty() ? nullptr : b.lengths.data();
            b.run.char_positions = b.positions.empty() ? nullptr : b.positions.data();
            b.run.char_widths = b.widths.empty() ? nullptr : b.widths.data();
            b.run.word_starts = b.words.empty() ? nullptr : b.words.data();
            runs.push_back(b.run);
        }
        vx_a11y_node_set_text_runs(a11y, runs.data(), static_cast<uint32_t>(runs.size()));
        update_text_selection();
    }

    // Byte offset -> (run, character). An offset where one run ends and the
    // next begins belongs to the next run.
    vx_a11y_text_position position_of(size_t offset) const {
        vx_a11y_text_position p{0, 0};
        for (size_t i = 0; i < runs_.size(); ++i) {
            const std::vector<size_t> &c = runs_[i].chars;
            if (offset < c.front()) {
                break;
            }
            p.run = static_cast<uint32_t>(i);
            const auto it = std::upper_bound(c.begin(), c.end(), offset);
            p.character = static_cast<uint32_t>(std::max<std::ptrdiff_t>(0, (it - c.begin()) - 1));
        }
        return p;
    }
    bool offset_of(vx_a11y_text_position p, size_t &out) const {
        if (p.run >= runs_.size() || p.character >= runs_[p.run].chars.size()) {
            return false;
        }
        out = runs_[p.run].chars[p.character];
        return true;
    }
    void update_text_selection() {
        if (a11y == nullptr || runs_.empty()) {
            return;
        }
        vx_a11y_node_set_text_selection(a11y, position_of(anchor_), position_of(caret_));
        window->a11y_dirty = true;
    }

    size_t caret_ = 0;
    size_t anchor_ = 0;
    std::string preedit_;
    int32_t preedit_cursor_ = -1;
    Edit last_edit_ = Edit::None;
    std::vector<Snapshot> undo_;
    std::vector<Snapshot> redo_;
    Scroller s_;
    bool bar_hot_ = false;
    bool bar_drag_ = false;
    std::vector<RunMap> runs_;
    const vx_text_layout *runs_layout_ = nullptr;
    std::string runs_text_;
    vx_rect runs_frame_{0.0f, 0.0f, 0.0f, 0.0f};
    float runs_scroll_ = -1.0f;
    TextBlock display_;
    TextBlock placeholder_block_;
};

} // namespace

std::unique_ptr<vx_widget> make_text_area(UiWindow *window) { return std::make_unique<TextArea>(window); }

} // namespace vexel::ui
