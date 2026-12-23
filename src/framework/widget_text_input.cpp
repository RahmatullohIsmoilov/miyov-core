// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2): TextInput, a single-line editor.
//
//   caret       bidi-aware visual Left/Right, Ctrl+Left/Right by word,
//               Home/End, mouse click; no blinking (a blinking caret would
//               wake the loop twice a second and break the idle budget)
//   selection   Shift+motion, Ctrl+A, mouse drag, double-click selects a word
//   clipboard   Ctrl+C/X/V, Ctrl+Insert, Shift+Insert, Shift+Delete
//               (mv_clipboard_*: the system clipboard)
//   undo/redo   Ctrl+Z, Ctrl+Y and Ctrl+Shift+Z; typing coalesces per word
//   IME         text input is enabled while focused; the composition is
//               shown underlined at the caret, the candidate window is
//               placed at it
//   a11y        TEXT_INPUT with value, one text run (characters, positions,
//               words), caret/selection, SetValue and SetTextSelection

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <new>

namespace miyov::ui {

namespace {

constexpr float kPadX = 8.0f;
constexpr size_t kMaxUndo = 200;

class TextInput final : public mv_widget {
  public:
    explicit TextInput(UiWindow *w) : mv_widget(MV_WIDGET_TEXT_INPUT, w) {}
    ~TextInput() override {
        if (has_focus() && window->window != nullptr) {
            mv_window_set_text_input_enabled(window->window, false);
        }
    }

    uint32_t a11y_role() const override { return MV_A11Y_ROLE_TEXT_INPUT; }
    bool focusable() const override { return true; }
    bool measures() const override { return true; }
    mv_size measure(mv_size available) override {
        (void)available;
        return mv_size{220.0f, control_height()};
    }

    // ---- text model -------------------------------------------------------------

    void text_changed(bool from_user) override {
        if (!from_user) {
            caret_ = anchor_ = text.size();
            preedit_.clear();
            last_edit_ = Edit::None;
        }
        caret_ = std::min(caret_, text.size());
        anchor_ = std::min(anchor_, text.size());
        invalidate();
        update_a11y();
        emit(MV_WIDGET_EVENT_CHANGE);
    }

    // ---- painting -----------------------------------------------------------------

    void paint(Painter &p) override {
        const Theme &t = theme();
        const float r = t.control_radius;
        const bool focused = has_focus();
        if (focused && window->focus_visible) {
            p.focus_ring(frame, r);
        }
        const bool on = is_enabled_in_tree();
        p.bordered(frame, r, on ? t.surface : t.control_bg, focused ? t.accent : t.control_border,
                   focused ? 1.5f : 1.0f);
        const mv_rect inner = inner_rect();
        refresh_display();
        const mv_size s = display_.size();
        const float ty = frame.y + std::round((frame.height - s.height) * 0.5f);
        const float tx = inner.x - scroll_x_;
        const mv_rect clip = intersect(inner, visible);
        p.push_clip(clip);
        if (text.empty() && preedit_.empty() && !placeholder.empty()) {
            placeholder_block_.update(text_context(), font(), placeholder, -1.0f);
            p.text(placeholder_block_, mv_point{inner.x, ty}, t.text_secondary, &clip);
        }
        const size_t a = std::min(caret_, anchor_);
        const size_t b = std::max(caret_, anchor_);
        if (a != b && display_.layout() != nullptr) {
            mv_rect rects[8];
            size_t n = 0;
            const mv_result rr = mv_text_layout_selection_rects(display_.layout(), shown(a), shown(b), rects, 8, &n);
            if (rr == MV_OK || rr == MV_ERROR_LIMIT_REACHED) {
                for (size_t i = 0; i < std::min<size_t>(n, 8); ++i) {
                    p.fill(mv_rect{tx + rects[i].x, ty + rects[i].y, rects[i].width, rects[i].height},
                           focused ? t.selection : mix(t.selection, t.control_border, 0.6f));
                }
            }
        }
        p.text(display_, mv_point{tx, ty}, on ? t.text : t.text_disabled, &clip);
        if (!preedit_.empty() && display_.layout() != nullptr) {
            mv_rect rects[8];
            size_t n = 0;
            const mv_result rr = mv_text_layout_selection_rects(display_.layout(), caret_, caret_ + preedit_.size(),
                                                                rects, 8, &n);
            if (rr == MV_OK || rr == MV_ERROR_LIMIT_REACHED) {
                for (size_t i = 0; i < std::min<size_t>(n, 8); ++i) {
                    p.fill(mv_rect{tx + rects[i].x, ty + rects[i].y + rects[i].height - 1.0f, rects[i].width, 1.0f},
                           t.text);
                }
            }
        }
        if (focused && window->active && on) {
            const mv_rect c = caret_rect();
            p.fill(mv_rect{std::round(c.x * p.scale) / p.scale, c.y, std::max(1.0f, 1.0f / p.scale) * 1.5f,
                           c.height},
                   t.text);
        }
        p.pop_clip();
    }

    // ---- keyboard -------------------------------------------------------------------

    bool on_key(const mv_event_key &k) override {
        if (!preedit_.empty()) {
            return true; // the input method owns the keys while composing
        }
        const bool shift = (k.modifiers & MV_MOD_SHIFT) != 0U;
        const bool ctrl = (k.modifiers & MV_MOD_CTRL) != 0U;
        const bool alt = (k.modifiers & (MV_MOD_ALT | MV_MOD_SUPER)) != 0U;
        if (alt) {
            return false;
        }
        switch (k.keycode) {
        case MV_KEY_LEFT:
            move(ctrl ? MV_CARET_PREV_WORD : MV_CARET_VISUAL_LEFT, shift);
            return true;
        case MV_KEY_RIGHT:
            move(ctrl ? MV_CARET_NEXT_WORD : MV_CARET_VISUAL_RIGHT, shift);
            return true;
        case MV_KEY_HOME:
            set_caret(0, shift);
            return true;
        case MV_KEY_END:
            set_caret(text.size(), shift);
            return true;
        case MV_KEY_BACKSPACE:
            if (!delete_selection()) {
                const size_t to = ctrl ? motion(MV_CARET_PREV_WORD) : prev_grapheme(caret_);
                erase(to, caret_, Edit::Delete);
            }
            return true;
        case MV_KEY_DELETE:
            if (shift && !ctrl) {
                cut();
                return true;
            }
            if (!delete_selection()) {
                const size_t to = ctrl ? motion(MV_CARET_NEXT_WORD) : next_grapheme(caret_);
                erase(caret_, to, Edit::Delete);
            }
            return true;
        case MV_KEY_INSERT:
            if (ctrl && !shift) {
                copy();
                return true;
            }
            if (shift && !ctrl) {
                paste();
                return true;
            }
            return false;
        case MV_KEY_ENTER:
        case MV_KEY_KP_ENTER:
            emit(MV_WIDGET_EVENT_SUBMIT);
            return true;
        default:
            break;
        }
        if (ctrl) {
            switch (k.keycode) {
            case MV_KEY_A:
                anchor_ = 0;
                caret_ = text.size();
                selection_changed();
                return true;
            case MV_KEY_C:
                copy();
                return true;
            case MV_KEY_X:
                cut();
                return true;
            case MV_KEY_V:
                paste();
                return true;
            case MV_KEY_Z:
                if (shift) {
                    redo();
                } else {
                    undo();
                }
                return true;
            case MV_KEY_Y:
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
        in.erase(std::remove_if(in.begin(), in.end(), [](char c) { return c == '\n' || c == '\r'; }), in.end());
        if (in.empty()) {
            return false;
        }
        const bool word_break = in == " ";
        insert(in, word_break ? Edit::None : Edit::Type);
        if (word_break) {
            last_edit_ = Edit::None; // the next word starts a new undo step
        }
        return true;
    }

    void on_composition() override {
        char buf[512];
        int32_t cursor = -1;
        const size_t n = mv_window_get_ime_composition(window->window, buf, sizeof(buf), &cursor);
        std::string next(buf, std::min(n, sizeof(buf) - 1));
        if (next == preedit_ && cursor == preedit_cursor_) {
            return;
        }
        if (!next.empty() && caret_ != anchor_) {
            delete_selection(); // composing replaces the selection
        }
        preedit_ = std::move(next);
        preedit_cursor_ = cursor;
        keep_caret_visible();
        invalidate();
        update_ime_rect();
    }

    // ---- mouse ----------------------------------------------------------------------

    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != MV_MOUSE_LEFT) {
            return false;
        }
        const size_t at = hit(e.pos);
        if (e.clicks >= 2) {
            // Select the word under the pointer.
            size_t a = at;
            size_t b = at;
            if (display_.layout() != nullptr) {
                mv_text_layout_move_caret(display_.layout(), std::min(at + 1, text.size()), MV_CARET_PREV_WORD, &a);
                mv_text_layout_move_caret(display_.layout(), a, MV_CARET_NEXT_WORD, &b);
            }
            anchor_ = std::min(a, text.size());
            caret_ = std::min(b, text.size());
            selection_changed();
            return true;
        }
        set_caret(at, (e.modifiers & MV_MOD_SHIFT) != 0U);
        return true;
    }
    void on_mouse_drag(const MouseEvent &e) override { set_caret(hit(e.pos), true); }

    // ---- focus ----------------------------------------------------------------------

    void on_focus(bool focused) override {
        if (window->window != nullptr) {
            mv_window_set_text_input_enabled(window->window, focused);
        }
        if (focused) {
            update_ime_rect();
        } else {
            preedit_.clear();
            last_edit_ = Edit::None;
        }
        mv_widget::on_focus(focused);
    }

    void placed_self(mv_point &offset) override {
        (void)offset;
        if (has_focus()) {
            update_ime_rect();
        }
        update_text_runs();
    }

    // ---- accessibility ----------------------------------------------------------------

    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y == nullptr) {
            return;
        }
        mv_a11y_node_set_value(a11y, text.c_str());
        mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_SET_VALUE);
        mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_SET_TEXT_SELECTION);
        mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_FOCUS);
        if (!placeholder.empty()) {
            mv_a11y_node_set_description(a11y, placeholder.c_str());
        }
        update_text_runs();
    }

    bool on_a11y_action(const A11yAction &a) override {
        if (a.action == MV_A11Y_ACTION_SET_VALUE && is_enabled_in_tree()) {
            push_undo();
            text = a.value;
            text.erase(std::remove_if(text.begin(), text.end(), [](char c) { return c == '\n' || c == '\r'; }),
                       text.end());
            caret_ = anchor_ = text.size();
            changed();
            return true;
        }
        if (a.action == MV_A11Y_ACTION_SET_TEXT_SELECTION) {
            anchor_ = char_to_byte(a.anchor.character);
            caret_ = char_to_byte(a.focus.character);
            selection_changed();
            return true;
        }
        return mv_widget::on_a11y_action(a);
    }

  private:
    enum class Edit { None, Type, Delete, Other };
    struct Snapshot {
        std::string text;
        size_t caret = 0;
        size_t anchor = 0;
    };

    mv_rect inner_rect() const { return mv_rect{frame.x + kPadX, frame.y, std::max(0.0f, frame.width - 2.0f * kPadX), frame.height}; }

    // The laid-out text: the document with the composition at the caret.
    void refresh_display() {
        std::string shown_text = text;
        if (!preedit_.empty()) {
            shown_text.insert(std::min(caret_, shown_text.size()), preedit_);
        }
        display_.update(text_context(), font(), shown_text, -1.0f);
    }
    // Offset in the document -> offset in the displayed text.
    size_t shown(size_t offset) const { return offset > caret_ ? offset + preedit_.size() : offset; }
    size_t shown_caret() const {
        if (preedit_.empty()) {
            return caret_;
        }
        return caret_ + static_cast<size_t>(preedit_cursor_ >= 0 ? preedit_cursor_ : static_cast<int32_t>(preedit_.size()));
    }

    // Caret in window coordinates.
    mv_rect caret_rect() {
        refresh_display();
        mv_rect r{0.0f, 0.0f, 0.0f, display_.size().height};
        if (display_.layout() != nullptr) {
            mv_text_layout_caret_rect(display_.layout(), shown_caret(), &r);
        }
        const mv_rect inner = inner_rect();
        const float ty = frame.y + std::round((frame.height - display_.size().height) * 0.5f);
        return mv_rect{inner.x - scroll_x_ + r.x, ty + r.y, 1.0f, r.height};
    }

    void keep_caret_visible() {
        refresh_display();
        mv_rect r{0.0f, 0.0f, 0.0f, 0.0f};
        if (display_.layout() != nullptr) {
            mv_text_layout_caret_rect(display_.layout(), shown_caret(), &r);
        }
        const float w = inner_rect().width - 2.0f;
        if (r.x - scroll_x_ > w) {
            scroll_x_ = r.x - w;
        } else if (r.x - scroll_x_ < 0.0f) {
            scroll_x_ = r.x;
        }
        const float max_scroll = std::max(0.0f, display_.size().width - w);
        scroll_x_ = std::clamp(scroll_x_, 0.0f, max_scroll);
    }

    void update_ime_rect() {
        if (window->window == nullptr || !has_focus()) {
            return;
        }
        const mv_rect c = caret_rect();
        mv_window_set_text_input_rect(window->window, &c);
    }

    size_t hit(mv_point p) {
        refresh_display();
        size_t out = 0;
        if (display_.layout() != nullptr) {
            const mv_rect inner = inner_rect();
            mv_text_layout_hit_test(display_.layout(), mv_point{p.x - inner.x + scroll_x_, 1.0f}, &out);
        }
        return std::min(out, text.size());
    }

    size_t motion(uint32_t m) {
        refresh_display();
        size_t out = caret_;
        if (display_.layout() != nullptr) {
            mv_text_layout_move_caret(display_.layout(), caret_, m, &out);
        }
        return std::min(out, text.size());
    }
    size_t prev_grapheme(size_t at) const { return mv_utf8_prev_grapheme(text.data(), text.size(), at); }
    size_t next_grapheme(size_t at) const { return mv_utf8_next_grapheme(text.data(), text.size(), at); }

    void move(uint32_t m, bool extend) {
        if (!extend && caret_ != anchor_ && (m == MV_CARET_VISUAL_LEFT || m == MV_CARET_VISUAL_RIGHT)) {
            // Collapse the selection to the side the arrow points to.
            const size_t edge = m == MV_CARET_VISUAL_LEFT ? std::min(caret_, anchor_) : std::max(caret_, anchor_);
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
        keep_caret_visible();
        update_ime_rect();
        invalidate();
        update_a11y();
        notify_text_binding();
        emit(MV_WIDGET_EVENT_CHANGE);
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
        mv_clipboard_set_text(window->window, text.data() + a, b - a);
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
        size_t n = mv_clipboard_get_text(window->window, buf.data(), buf.size());
        if (n >= buf.size()) {
            buf.assign(n + 1, '\0');
            n = mv_clipboard_get_text(window->window, buf.data(), buf.size());
        }
        buf.resize(std::min(n, buf.size() - 1));
        for (char &c : buf) {
            if (c == '\n' || c == '\r' || c == '\t') {
                c = ' ';
            }
        }
        if (!buf.empty()) {
            // A paste is its own undo step, also right after typing.
            last_edit_ = Edit::None;
            insert(buf, Edit::Other);
            last_edit_ = Edit::None;
        }
    }

    void undo() {
        if (undo_.empty()) {
            return;
        }
        try {
            redo_.push_back(Snapshot{text, caret_, anchor_});
        } catch (const std::bad_alloc &) {
            return;
        }
        Snapshot s = std::move(undo_.back());
        undo_.pop_back();
        text = std::move(s.text);
        caret_ = std::min(s.caret, text.size());
        anchor_ = std::min(s.anchor, text.size());
        last_edit_ = Edit::None;
        changed();
    }

    void redo() {
        if (redo_.empty()) {
            return;
        }
        try {
            undo_.push_back(Snapshot{text, caret_, anchor_});
        } catch (const std::bad_alloc &) {
            return;
        }
        Snapshot s = std::move(redo_.back());
        redo_.pop_back();
        text = std::move(s.text);
        caret_ = std::min(s.caret, text.size());
        anchor_ = std::min(s.anchor, text.size());
        last_edit_ = Edit::None;
        changed();
    }

    // ---- a11y text run ------------------------------------------------------------

    size_t char_to_byte(uint32_t character) const {
        if (character < char_starts_.size()) {
            return char_starts_[character];
        }
        return text.size();
    }

    uint32_t byte_to_char(size_t byte) const {
        auto it = std::upper_bound(char_starts_.begin(), char_starts_.end(), byte);
        const auto index = static_cast<size_t>(it - char_starts_.begin());
        if (index > 0 && char_starts_[index - 1] == byte) {
            return static_cast<uint32_t>(index - 1);
        }
        return static_cast<uint32_t>(std::min(index, char_starts_.size()));
    }

    void update_text_runs() {
        if (a11y == nullptr) {
            return;
        }
        refresh_display();
        // Unchanged text, layout and position: only the selection may move.
        if (runs_layout_ == display_.layout() && runs_text_ == text && same_rect(runs_frame_, frame) &&
            runs_scroll_ == scroll_x_ && runs_preedit_ == preedit_ && display_.layout() != nullptr) {
            update_text_selection();
            return;
        }
        runs_layout_ = display_.layout();
        runs_text_ = text;
        runs_frame_ = frame;
        runs_scroll_ = scroll_x_;
        runs_preedit_ = preedit_;
        char_starts_.clear();
        std::vector<uint8_t> lengths;
        std::vector<float> positions;
        std::vector<float> widths;
        std::vector<uint8_t> words;
        refresh_display();
        // Characters: grapheme clusters, cut at code points past 255 bytes.
        for (size_t g = 0; g < text.size();) {
            const size_t next = std::min(std::max(next_grapheme(g), g + 1), text.size());
            for (size_t c = g; c < next;) {
                size_t stop = std::min(next, c + 255);
                while (stop < next && (static_cast<unsigned char>(text[stop]) & 0xC0U) == 0x80U) {
                    --stop;
                }
                char_starts_.push_back(c);
                lengths.push_back(static_cast<uint8_t>(stop - c));
                c = stop;
            }
            g = next;
        }
        float prev_x = 0.0f;
        for (size_t i = 0; i < char_starts_.size(); ++i) {
            mv_rect r0{};
            mv_rect r1{};
            const size_t s0 = char_starts_[i];
            const size_t s1 = i + 1 < char_starts_.size() ? char_starts_[i + 1] : text.size();
            if (preedit_.empty() && display_.layout() != nullptr) {
                mv_text_layout_caret_rect(display_.layout(), s0, &r0);
                mv_text_layout_caret_rect(display_.layout(), s1, &r1);
            }
            const float x0 = std::min(r0.x, r1.x);
            positions.push_back(std::max(prev_x, x0));
            widths.push_back(std::fabs(r1.x - r0.x));
            prev_x = positions.back();
            const unsigned char first = static_cast<unsigned char>(text[s0]);
            const bool space = first == ' ' || first == '\t';
            const bool prev_space = i == 0 || text[char_starts_[i - 1]] == ' ' || text[char_starts_[i - 1]] == '\t';
            if (!space && prev_space && words.size() < 255) {
                words.push_back(static_cast<uint8_t>(std::min<size_t>(i, 255)));
            }
        }
        const bool with_words = char_starts_.size() <= 255;
        const mv_rect inner = inner_rect();
        const float ty = frame.y + std::round((frame.height - display_.size().height) * 0.5f);
        mv_a11y_text_run run{};
        run.struct_size = sizeof(run);
        run.direction = MV_A11Y_TEXT_LTR;
        if (display_.layout() != nullptr) {
            mv_text_line line{};
            if (mv_text_layout_get_line(display_.layout(), 0, &line) == MV_OK && line.direction == MV_TEXT_DIRECTION_RTL) {
                run.direction = MV_A11Y_TEXT_RTL;
            }
        }
        run.text_utf8 = text.data();
        run.text_length = text.size();
        run.bounds = mv_rect{inner.x - scroll_x_, ty, std::max(1.0f, display_.size().width),
                             std::max(1.0f, display_.size().height)};
        run.char_lengths = lengths.data();
        run.char_positions = run.direction == MV_A11Y_TEXT_LTR && !positions.empty() ? positions.data() : nullptr;
        run.char_widths = run.direction == MV_A11Y_TEXT_LTR && !widths.empty() ? widths.data() : nullptr;
        run.word_starts = with_words && !words.empty() ? words.data() : nullptr;
        run.char_count = static_cast<uint32_t>(lengths.size());
        run.word_count = with_words ? static_cast<uint32_t>(words.size()) : 0U;
        mv_a11y_node_set_text_runs(a11y, &run, 1);
        update_text_selection();
    }

    void update_text_selection() {
        if (a11y == nullptr) {
            return;
        }
        const mv_a11y_text_position anchor{0, byte_to_char(anchor_)};
        const mv_a11y_text_position focus{0, byte_to_char(caret_)};
        mv_a11y_node_set_text_selection(a11y, anchor, focus);
        window->a11y_dirty = true;
    }

    size_t caret_ = 0;
    size_t anchor_ = 0;
    std::string preedit_;
    int32_t preedit_cursor_ = -1;
    float scroll_x_ = 0.0f;
    Edit last_edit_ = Edit::None;
    std::vector<Snapshot> undo_;
    std::vector<Snapshot> redo_;
    std::vector<size_t> char_starts_;
    // What the published text run was built from.
    const mv_text_layout *runs_layout_ = nullptr;
    std::string runs_text_;
    mv_rect runs_frame_{0.0f, 0.0f, 0.0f, 0.0f};
    float runs_scroll_ = 0.0f;
    std::string runs_preedit_;
    TextBlock display_;
    TextBlock placeholder_block_;
};

} // namespace

std::unique_ptr<mv_widget> make_text_input(UiWindow *window) { return std::make_unique<TextInput>(window); }

} // namespace miyov::ui
