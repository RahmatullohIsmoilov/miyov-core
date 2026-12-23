// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2), Phase 4 widget pack: TextArea, a multi-line editor.
//
//   layout      wraps at the widget's width; "\n" breaks paragraphs; a
//               vertical scroll bar appears when the text is taller. Each
//               paragraph is shaped on its own, only when it is on screen
//               (or the caret goes there), and again only when it changes:
//               typing in a long document reshapes one paragraph, and a
//               document on a hidden tab page is not shaped at all.
//               Paragraphs not shaped yet count with an estimated height.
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
//               SetValue and SetTextSelection. Paragraphs not shaped yet are
//               published with their characters and words, one run each,
//               without character positions.

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <new>

namespace miyov::ui {

namespace {

constexpr float kPad = 8.0f;
constexpr size_t kMaxUndo = 200;

// ---- the document: one shaped layout per paragraph ---------------------------------

// A11y text runs of one paragraph, relative to the paragraph: byte offsets
// from its start, bounds from its top-left.
struct ParaRun {
    mv_a11y_text_run run{};
    std::vector<size_t> chars; // start of each character, then the run's end
    std::vector<uint8_t> lengths;
    std::vector<float> positions;
    std::vector<float> widths;
    std::vector<uint8_t> words;
};

struct Para {
    std::string text; // without the "\n" that ends it
    size_t start = 0; // byte offset in the document
    float y = 0.0f;
    float height = 0.0f; // shaped, or estimated
    bool shaped = false;
    TextBlock block;
    bool runs_valid = false;
    bool runs_geometry = false; // runs built from the shaped layout
    bool runs_break = false;    // runs end with the "\n" (not the last paragraph)
    bool clusters_valid = false;
    std::vector<size_t> clusters; // start of each grapheme cluster (text only)
    std::vector<ParaRun> runs;
};

class Document {
  public:
    // Sets the text (reusing the paragraphs that did not change), the font
    // and the wrap width. Changed paragraphs lose their shaping.
    void set(mv_text_context *ctx, mv_font *font, const std::string &text, float width, float line_height,
             float char_width) {
        ctx_ = ctx;
        line_height_ = line_height;
        char_width_ = std::max(1.0f, char_width);
        if (font != font_ || width != width_) {
            font_ = font;
            width_ = width;
            for (auto &p : paras_) {
                if (p->shaped) {
                    p->shaped = false;
                    p->block.reset();
                }
                p->runs_valid = false;
            }
        }
        if (text == text_ && !paras_.empty()) {
            return;
        }
        text_ = text;
        std::vector<std::string> parts;
        size_t at = 0;
        for (;;) {
            const size_t nl = text.find('\n', at);
            if (nl == std::string::npos) {
                parts.push_back(text.substr(at));
                break;
            }
            parts.push_back(text.substr(at, nl - at));
            at = nl + 1;
        }
        // Keep the unchanged paragraphs at both ends.
        size_t prefix = 0;
        while (prefix < parts.size() && prefix < paras_.size() && paras_[prefix]->text == parts[prefix]) {
            ++prefix;
        }
        size_t suffix = 0;
        while (suffix < parts.size() - prefix && suffix < paras_.size() - prefix &&
               paras_[paras_.size() - 1 - suffix]->text == parts[parts.size() - 1 - suffix]) {
            ++suffix;
        }
        std::vector<std::unique_ptr<Para>> next;
        next.reserve(parts.size());
        for (size_t i = 0; i < prefix; ++i) {
            next.push_back(std::move(paras_[i]));
        }
        for (size_t i = prefix; i < parts.size() - suffix; ++i) {
            auto p = std::make_unique<Para>();
            p->text = std::move(parts[i]);
            p->height = estimate(p->text);
            next.push_back(std::move(p));
        }
        for (size_t i = paras_.size() - suffix; i < paras_.size(); ++i) {
            next.push_back(std::move(paras_[i]));
        }
        paras_ = std::move(next);
        size_t start = 0;
        for (auto &p : paras_) {
            p->start = start;
            start += p->text.size() + 1;
        }
        place();
    }
    void reset() {
        paras_.clear();
        text_.clear();
        font_ = nullptr;
    }
    bool ready() const { return font_ != nullptr && ctx_ != nullptr && !paras_.empty(); }
    float height() const {
        return paras_.empty() ? line_height_ : std::max(line_height_, paras_.back()->y + paras_.back()->height);
    }
    size_t count() const { return paras_.size(); }
    Para &para(size_t i) { return *paras_[i]; }
    const Para &para(size_t i) const { return *paras_[i]; }
    size_t size() const { return text_.size(); }

    // Shapes the paragraphs that overlap [y0, y1); heights can change, so
    // it repeats until the range is covered by shaped paragraphs.
    void shape_range(float y0, float y1) {
        for (int pass = 0; pass < 4; ++pass) {
            bool changed = false;
            for (size_t i = index_at_y(y0); i < paras_.size() && paras_[i]->y < y1; ++i) {
                changed = ensure(i) || changed;
            }
            if (!changed) {
                return;
            }
        }
    }
    // Shapes paragraph i; returns true if its height changed.
    bool ensure(size_t i) {
        Para &p = *paras_[i];
        if (p.shaped || !ready()) {
            return false;
        }
        p.block.update(ctx_, font_, p.text, width_);
        p.shaped = true;
        p.runs_valid = false;
        const float h = p.block.layout() != nullptr ? std::max(p.block.size().height, line_height_) : line_height_;
        if (h == p.height) {
            return false;
        }
        p.height = h;
        place();
        return true;
    }

    size_t index_of(size_t offset) const {
        if (paras_.empty()) {
            return 0;
        }
        const auto it = std::upper_bound(paras_.begin(), paras_.end(), offset,
                                         [](size_t o, const std::unique_ptr<Para> &p) { return o < p->start; });
        return it == paras_.begin() ? 0 : static_cast<size_t>(it - paras_.begin()) - 1;
    }
    size_t index_at_y(float y) const {
        if (paras_.empty()) {
            return 0;
        }
        const auto it = std::upper_bound(paras_.begin(), paras_.end(), y,
                                         [](float v, const std::unique_ptr<Para> &p) { return v < p->y; });
        return it == paras_.begin() ? 0 : static_cast<size_t>(it - paras_.begin()) - 1;
    }

    // Caret box at a document offset, relative to the document's top-left.
    mv_rect caret_rect(size_t offset) {
        if (!ready()) {
            return mv_rect{0.0f, 0.0f, 0.0f, line_height_};
        }
        const size_t i = index_of(offset);
        ensure(i);
        const Para &p = *paras_[i];
        mv_rect r{0.0f, 0.0f, 0.0f, line_height_};
        if (p.block.layout() != nullptr) {
            mv_text_layout_caret_rect(p.block.layout(), std::min(offset - p.start, p.text.size()), &r);
        }
        r.y += p.y;
        return r;
    }

    size_t hit(mv_point at) {
        if (!ready()) {
            return 0;
        }
        size_t i = index_at_y(at.y);
        if (ensure(i)) {
            i = index_at_y(at.y);
            ensure(i);
        }
        const Para &p = *paras_[i];
        size_t out = 0;
        if (p.block.layout() != nullptr) {
            mv_text_layout_hit_test(p.block.layout(), mv_point{at.x, at.y - p.y}, &out);
        }
        return p.start + std::min(out, p.text.size());
    }

    size_t move(size_t offset, uint32_t motion) {
        if (!ready()) {
            return offset;
        }
        const size_t i = index_of(offset);
        ensure(i);
        const Para &p = *paras_[i];
        const size_t local = std::min(offset - p.start, p.text.size());
        size_t out = local;
        if (p.block.layout() != nullptr) {
            mv_text_layout_move_caret(p.block.layout(), local, motion, &out);
        }
        out = std::min(out, p.text.size());
        const bool first = i == 0;
        const bool last = i + 1 == paras_.size();
        switch (motion) {
        case MV_CARET_LINE_UP:
        case MV_CARET_LINE_DOWN: {
            const bool up = motion == MV_CARET_LINE_UP;
            const uint32_t line = line_of(p, local);
            const uint32_t lines = line_count(p);
            if ((up && line > 0) || (!up && line + 1 < lines)) {
                return p.start + out;
            }
            if ((up && first) || (!up && last)) {
                return up ? 0 : text_.size(); // past the first or last line
            }
            const float x = caret_rect(offset).x;
            const size_t j = up ? i - 1 : i + 1;
            ensure(j);
            const Para &q = *paras_[j];
            return hit(mv_point{x, up ? q.y + q.height - 1.0f : q.y + 1.0f});
        }
        case MV_CARET_PREV_CHAR:
        case MV_CARET_PREV_WORD:
            if (local == 0 && !first) {
                return p.start - 1; // the end of the previous paragraph
            }
            return p.start + out;
        case MV_CARET_NEXT_CHAR:
        case MV_CARET_NEXT_WORD:
            if (local == p.text.size() && !last) {
                return paras_[i + 1]->start;
            }
            return p.start + out;
        case MV_CARET_VISUAL_LEFT:
        case MV_CARET_VISUAL_RIGHT:
            if (out == local) {
                if (local == 0 && !first) {
                    return p.start - 1;
                }
                if (local == p.text.size() && !last) {
                    return paras_[i + 1]->start;
                }
            }
            return p.start + out;
        default:
            return p.start + out;
        }
    }

    // Selection boxes of [a, b) in the paragraphs that overlap [y0, y1),
    // relative to the document. A selected paragraph break shows as a
    // zero-width box at the end of its line (drawn a few pixels wide).
    void selection_rects(size_t a, size_t b, float y0, float y1, std::vector<mv_rect> &out) {
        out.clear();
        if (!ready() || a >= b) {
            return;
        }
        for (size_t i = std::max(index_of(a), index_at_y(y0)); i < paras_.size(); ++i) {
            if (paras_[i]->start > b || paras_[i]->y >= y1) {
                break;
            }
            ensure(i);
            const Para &p = *paras_[i];
            const size_t la = a > p.start ? std::min(a - p.start, p.text.size()) : 0;
            const size_t lb = std::min(b - p.start, p.text.size());
            if (la < lb && p.block.layout() != nullptr) {
                size_t n = 0;
                mv_text_layout_selection_rects(p.block.layout(), la, lb, nullptr, 0, &n);
                std::vector<mv_rect> rects(n);
                if (n > 0 && mv_text_layout_selection_rects(p.block.layout(), la, lb, rects.data(), n, &n) == MV_OK) {
                    for (mv_rect r : rects) {
                        r.y += p.y;
                        out.push_back(r);
                    }
                }
            }
            if (b > p.start + p.text.size() && i + 1 < paras_.size() && p.block.layout() != nullptr) {
                mv_rect r{};
                mv_text_layout_caret_rect(p.block.layout(), p.text.size(), &r);
                out.push_back(mv_rect{r.x, r.y + p.y, 0.0f, r.height});
            }
        }
    }

  private:
    float estimate(const std::string &t) const {
        if (width_ <= 0.0f || t.empty()) {
            return line_height_;
        }
        // Bytes per character vary by script; this only has to be close
        // enough for the scroll bar until the paragraph is shaped.
        const float lines = std::ceil(static_cast<float>(t.size()) * char_width_ / width_);
        return line_height_ * std::max(1.0f, lines);
    }
    void place() {
        float y = 0.0f;
        for (auto &p : paras_) {
            p->y = y;
            y += p->height;
        }
    }
    static uint32_t line_count(const Para &p) {
        uint32_t n = 0;
        mv_text_line l{};
        while (p.block.layout() != nullptr && mv_text_layout_get_line(p.block.layout(), n, &l) == MV_OK) {
            ++n;
        }
        return std::max<uint32_t>(n, 1);
    }
    static uint32_t line_of(const Para &p, size_t local) {
        uint32_t line = 0;
        mv_text_line l{};
        for (uint32_t i = 1; p.block.layout() != nullptr && mv_text_layout_get_line(p.block.layout(), i, &l) == MV_OK;
             ++i) {
            if (l.byte_start > local) {
                break;
            }
            line = i;
        }
        return line;
    }

    std::vector<std::unique_ptr<Para>> paras_;
    std::string text_;
    mv_text_context *ctx_ = nullptr;
    mv_font *font_ = nullptr;
    float width_ = -1.0f;
    float line_height_ = 16.0f;
    float char_width_ = 7.0f;
};

// ---- the widget ------------------------------------------------------------------

class TextArea final : public mv_widget {
  public:
    explicit TextArea(UiWindow *w) : mv_widget(MV_WIDGET_TEXT_AREA, w) {}
    ~TextArea() override {
        if (has_focus() && window->window != nullptr) {
            mv_window_set_text_input_enabled(window->window, false);
        }
    }

    uint32_t a11y_role() const override { return MV_A11Y_ROLE_MULTILINE_TEXT_INPUT; }
    bool focusable() const override { return true; }
    bool is_scroller() const override { return true; }
    void default_style(mv_layout_style &st) override {
        st.width = mv_dimension{360.0f, MV_UNIT_POINTS};
        st.height = mv_dimension{140.0f, MV_UNIT_POINTS};
        st.flex_shrink = 1.0f;
    }
    // Fonts live as long as the app, so the document notices a new font
    // (or size) itself and keeps its shaping when only colors change.
    void on_theme_changed() override {
        placeholder_block_.reset();
        runs_published_ = false;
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
        emit(MV_WIDGET_EVENT_CHANGE);
    }

    void placed_self(mv_point &offset) override {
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
        const mv_color field = on ? t.surface : t.control_bg;
        p.bordered(frame, r, field, focused ? t.accent : t.control_border, focused ? 1.5f : 1.0f);
        const mv_rect clip = intersect(inset(frame, 2.0f, 2.0f), visible);
        if (empty(clip)) {
            return;
        }
        refresh_display();
        const mv_point o = origin();
        // The document range on screen (and damaged).
        const mv_rect area = intersect(clip, p.damage);
        const float y0 = area.y - o.y;
        const float y1 = area.y + area.height - o.y;
        doc_.shape_range(y0, y1);
        p.push_clip(clip);
        const mv_color saved = p.bg;
        p.bg = field;
        if (text.empty() && preedit_.empty() && !placeholder.empty()) {
            placeholder_block_.update(text_context(), font(), placeholder, text_width());
            p.text(placeholder_block_, o, t.text_secondary, &clip);
        }
        const size_t a = std::min(caret_, anchor_);
        const size_t b = std::max(caret_, anchor_);
        if (a != b) {
            doc_.selection_rects(shown(a), shown(b), y0, y1, rects_);
            for (const mv_rect &sr : rects_) {
                const mv_rect rr{o.x + sr.x, o.y + sr.y, std::max(sr.width, 4.0f), sr.height};
                if (!empty(intersect(rr, p.damage))) {
                    p.fill(rr, focused ? t.selection : mix(t.selection, t.control_border, 0.6f));
                }
            }
        }
        const mv_color ink = on ? t.text : t.text_disabled;
        for (size_t i = doc_.index_at_y(y0); i < doc_.count() && doc_.para(i).y < y1; ++i) {
            const Para &para = doc_.para(i);
            if (para.block.layout() != nullptr) {
                p.text(para.block, mv_point{o.x, o.y + para.y}, ink, &clip);
            }
        }
        if (!preedit_.empty()) {
            doc_.selection_rects(caret_, caret_ + preedit_.size(), y0, y1, rects_);
            for (const mv_rect &pr : rects_) {
                p.fill(mv_rect{o.x + pr.x, o.y + pr.y + pr.height - 1.0f, pr.width, 1.0f}, t.text);
            }
        }
        if (focused && window->active && on) {
            const mv_rect c = caret_rect();
            p.fill(mv_rect{std::round(c.x * p.scale) / p.scale, c.y, std::max(1.0f, 1.0f / p.scale) * 1.5f,
                           c.height},
                   t.text);
        }
        p.bg = saved;
        p.pop_clip();
    }
    void paint_overlay(Painter &p) override { s_.paint(p, inset(frame, 1.0f, 1.0f), bar_hot_); }

    // ---- keyboard -------------------------------------------------------------------

    bool on_key(const mv_event_key &k) override {
        if (!preedit_.empty()) {
            return true; // the input method owns the keys while composing
        }
        const bool shift = (k.modifiers & MV_MOD_SHIFT) != 0U;
        const bool ctrl = (k.modifiers & MV_MOD_CTRL) != 0U;
        if ((k.modifiers & (MV_MOD_ALT | MV_MOD_SUPER)) != 0U) {
            return false;
        }
        switch (k.keycode) {
        case MV_KEY_LEFT:
            move(ctrl ? MV_CARET_PREV_WORD : MV_CARET_VISUAL_LEFT, shift);
            return true;
        case MV_KEY_RIGHT:
            move(ctrl ? MV_CARET_NEXT_WORD : MV_CARET_VISUAL_RIGHT, shift);
            return true;
        case MV_KEY_UP:
            if (ctrl) {
                scroll_to(s_.offset - line_height());
            } else {
                set_caret(motion(MV_CARET_LINE_UP), shift);
            }
            return true;
        case MV_KEY_DOWN:
            if (ctrl) {
                scroll_to(s_.offset + line_height());
            } else {
                set_caret(motion(MV_CARET_LINE_DOWN), shift);
            }
            return true;
        case MV_KEY_PAGE_UP:
        case MV_KEY_PAGE_DOWN: {
            const int lines = std::max(1, static_cast<int>(std::floor(s_.viewport / line_height())) - 1);
            size_t at = caret_;
            for (int i = 0; i < lines; ++i) {
                at = motion_from(at, k.keycode == MV_KEY_PAGE_UP ? MV_CARET_LINE_UP : MV_CARET_LINE_DOWN);
            }
            scroll_to(s_.offset + (k.keycode == MV_KEY_PAGE_UP ? -1.0f : 1.0f) * static_cast<float>(lines) *
                                      line_height());
            set_caret(at, shift);
            return true;
        }
        case MV_KEY_HOME:
            set_caret(ctrl ? 0 : motion(MV_CARET_LINE_START), shift);
            return true;
        case MV_KEY_END:
            set_caret(ctrl ? text.size() : motion(MV_CARET_LINE_END), shift);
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
            if (ctrl) {
                emit(MV_WIDGET_EVENT_SUBMIT); // Ctrl+Enter submits, Enter breaks the line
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
        const size_t n = mv_window_get_ime_composition(window->window, buf, sizeof(buf), &cursor);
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
        if (e.button != MV_MOUSE_LEFT) {
            return false;
        }
        const mv_rect bar_frame = inset(frame, 1.0f, 1.0f);
        if (s_.over_bar(bar_frame, e.pos)) {
            const bool drag = s_.press(bar_frame, e.pos, std::max(line_height(), s_.viewport - line_height()));
            bar_drag_ = drag;
            scrolled();
            return drag;
        }
        const size_t at = hit(e.pos);
        if (e.clicks >= 2) {
            refresh_display();
            const size_t a = std::min(doc_.move(std::min(at + 1, text.size()), MV_CARET_PREV_WORD), text.size());
            const size_t b = std::min(doc_.move(a, MV_CARET_NEXT_WORD), text.size());
            anchor_ = a;
            caret_ = b;
            selection_changed();
            return true;
        }
        set_caret(at, (e.modifiers & MV_MOD_SHIFT) != 0U);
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
    void on_mouse_move(mv_point p) override {
        const bool hot = s_.over_bar(inset(frame, 1.0f, 1.0f), p);
        if (hot != bar_hot_) {
            bar_hot_ = hot;
            invalidate(mv_rect{frame.x + frame.width - kScrollBarHit, frame.y, kScrollBarHit, frame.height});
        }
    }
    bool on_wheel(const mv_event_wheel &w, mv_point p) override {
        (void)p;
        if (!s_.can_scroll() || w.delta_y == 0.0f) {
            return false;
        }
        scroll_to(s_.offset - w.delta_y * kWheelStep);
        return true;
    }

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
            text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
            caret_ = anchor_ = text.size();
            changed();
            return true;
        }
        if (a.action == MV_A11Y_ACTION_SET_TEXT_SELECTION) {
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
        return mv_widget::on_a11y_action(a);
    }

    void scroll_to_show(const mv_rect &r) override {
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

    float text_width() const { return std::max(8.0f, frame.width - 2.0f * kPad - kScrollBarHit * 0.5f); }
    mv_point origin() const { return mv_point{frame.x + kPad, frame.y + kPad - s_.offset}; }
    float line_height() const {
        mv_font_metrics m{};
        if (mv_font *f = font()) {
            mv_font_get_metrics(f, &m);
        }
        return std::max(m.line_height, theme().font_size * 1.2f);
    }

    // Shaped only while on screen at its real width: a TextArea on a hidden
    // tab page (or not placed yet) is not shaped at all.
    bool can_shape() const { return placed && frame.width > 2.0f * kPad && is_shown_in_tree(); }
    void refresh_display() {
        if (!can_shape()) {
            return;
        }
        if (preedit_.empty()) {
            doc_.set(text_context(), font(), text, text_width(), line_height(), theme().font_size * 0.5f);
        } else {
            std::string shown_text = text;
            shown_text.insert(std::min(caret_, shown_text.size()), preedit_);
            doc_.set(text_context(), font(), shown_text, text_width(), line_height(), theme().font_size * 0.5f);
        }
        // What is on screen is shaped, so the scroll extent and caret are
        // exact there.
        const float margin = line_height() * 2.0f;
        doc_.shape_range(s_.offset - margin, s_.offset + std::max(0.0f, frame.height - 2.0f * kPad) + margin);
    }
    void update_scroll_extent() {
        s_.viewport = std::max(0.0f, frame.height - 2.0f * kPad);
        s_.content = std::max(doc_.height(), line_height());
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

    mv_rect caret_rect() {
        refresh_display();
        mv_rect r{0.0f, 0.0f, 0.0f, line_height()};
        if (doc_.ready()) {
            r = doc_.caret_rect(shown_caret());
        }
        const mv_point o = origin();
        return mv_rect{o.x + r.x, o.y + r.y, 1.0f, std::max(1.0f, r.height)};
    }

    // Shaping the paragraphs that come into view can change the heights
    // above the caret (estimates become exact), so check again.
    void keep_caret_visible() {
        for (int pass = 0; pass < 3; ++pass) {
            const mv_rect c = caret_rect();
            const float top = frame.y + kPad;
            const float bottom = frame.y + frame.height - kPad;
            const float before = s_.offset;
            if (c.y < top) {
                scroll_to(s_.offset - (top - c.y));
            } else if (c.y + c.height > bottom) {
                scroll_to(s_.offset + (c.y + c.height - bottom));
            }
            if (s_.offset == before) {
                return;
            }
            update_scroll_extent();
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
        refresh_display();
        update_scroll_extent();
        invalidate();
        update_ime_rect();
        update_text_runs();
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
        if (!doc_.ready()) {
            return text.size();
        }
        const mv_point o = origin();
        return std::min(doc_.hit(mv_point{p.x - o.x, p.y - o.y}), text.size());
    }
    size_t motion_from(size_t at, uint32_t m) {
        refresh_display();
        if (!doc_.ready()) {
            return at;
        }
        return std::min(doc_.move(at, m), text.size());
    }
    size_t motion(uint32_t m) { return motion_from(caret_, m); }
    size_t prev_grapheme(size_t at) const { return mv_utf8_prev_grapheme(text.data(), text.size(), at); }
    size_t next_grapheme(size_t at) const { return mv_utf8_next_grapheme(text.data(), text.size(), at); }

    void move(uint32_t m, bool extend) {
        if (!extend && caret_ != anchor_ && (m == MV_CARET_VISUAL_LEFT || m == MV_CARET_VISUAL_RIGHT)) {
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
        refresh_display();
        update_scroll_extent();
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

    // The runs of each paragraph are built once per shaping (or once per
    // text, without positions, while it is not shaped) and kept with the
    // paragraph; publishing joins them and shifts them to the window.
    void update_text_runs() {
        if (a11y == nullptr) {
            return;
        }
        refresh_display();
        if (!preedit_.empty() || !doc_.ready()) {
            return; // while composing the document holds the preedit too
        }
        bool rebuilt = false;
        for (size_t i = 0; i < doc_.count(); ++i) {
            Para &para = doc_.para(i);
            const bool has_break = i + 1 < doc_.count();
            if (!para.runs_valid || para.runs_geometry != para.shaped || para.runs_break != has_break) {
                build_para_runs(para, has_break);
                rebuilt = true;
            }
        }
        if (!rebuilt && runs_published_ && same_rect(runs_frame_, frame) && runs_scroll_ == s_.offset) {
            update_text_selection();
            return;
        }
        runs_published_ = true;
        runs_frame_ = frame;
        runs_scroll_ = s_.offset;
        const mv_point o = origin();
        std::vector<mv_a11y_text_run> runs;
        runs_.clear();
        for (size_t i = 0; i < doc_.count(); ++i) {
            const Para &para = doc_.para(i);
            for (const ParaRun &pr : para.runs) {
                mv_a11y_text_run run = pr.run;
                run.bounds.x += o.x;
                run.bounds.y += o.y + para.y;
                run.text_utf8 = text.data() + para.start + pr.chars.front();
                run.char_lengths = pr.lengths.empty() ? nullptr : pr.lengths.data();
                run.char_positions = pr.positions.empty() ? nullptr : pr.positions.data();
                run.char_widths = pr.widths.empty() ? nullptr : pr.widths.data();
                run.word_starts = pr.words.empty() ? nullptr : pr.words.data();
                runs.push_back(run);
                RunMap map;
                map.chars.reserve(pr.chars.size());
                for (size_t c : pr.chars) {
                    map.chars.push_back(para.start + c);
                }
                runs_.push_back(std::move(map));
            }
        }
        mv_a11y_node_set_text_runs(a11y, runs.data(), static_cast<uint32_t>(runs.size()));
        update_text_selection();
    }

    // Runs of one paragraph: one per visual line when shaped (the last line
    // takes the "\n" that ends the paragraph), else one for the paragraph
    // (split every 255 characters) with no character positions.
    static void build_para_runs(Para &para, bool has_break) {
        para.runs.clear();
        para.runs_valid = true;
        para.runs_geometry = para.shaped;
        para.runs_break = has_break;
        const std::string &t = para.text;
        const size_t full = t.size() + (has_break ? 1U : 0U);
        if (!para.clusters_valid) {
            para.clusters.clear();
            for (size_t g = 0; g < t.size(); g = next_cluster(t.data(), t.size(), g)) {
                para.clusters.push_back(g);
            }
            para.clusters_valid = true;
        }
        const mv_text_layout *layout = para.shaped ? para.block.layout() : nullptr;
        std::vector<mv_text_line> lines;
        for (uint32_t i = 0; layout != nullptr; ++i) {
            mv_text_line l{};
            if (mv_text_layout_get_line(layout, i, &l) != MV_OK) {
                break;
            }
            lines.push_back(l);
        }
        if (lines.empty()) {
            mv_text_line l{};
            l.width = 0.0f;
            l.height = para.height;
            lines.push_back(l);
        }
        std::vector<size_t> starts;
        std::vector<mv_rect> boxes;
        std::vector<mv_text_cluster> line_clusters;
        for (size_t li = 0; li < lines.size(); ++li) {
            const mv_text_line &line = lines[li];
            const size_t begin = li == 0 ? 0 : std::min(line.byte_start, t.size());
            const size_t end = li + 1 < lines.size() ? std::min(lines[li + 1].byte_start, t.size()) : full;
            const bool rtl = line.direction == MV_TEXT_DIRECTION_RTL;
            starts.clear();
            const size_t text_end = std::min(end, t.size());
            auto cl = std::lower_bound(para.clusters.begin(), para.clusters.end(), begin);
            for (; cl != para.clusters.end() && *cl < text_end; ++cl) {
                // A cluster longer than 255 bytes is split at code points.
                const size_t next = cl + 1 != para.clusters.end() ? std::min(*(cl + 1), text_end) : text_end;
                for (size_t at = *cl; at < next;) {
                    starts.push_back(at);
                    size_t stop = std::min(next, at + 255);
                    while (stop < next && (static_cast<unsigned char>(t[stop]) & 0xC0U) == 0x80U) {
                        --stop;
                    }
                    at = stop;
                }
            }
            if (end > t.size()) {
                starts.push_back(t.size()); // the paragraph break
            }
            // Each character's box from the line's clusters (one query).
            line_clusters.clear();
            if (layout != nullptr) {
                size_t n = 0;
                mv_text_layout_get_line_clusters(layout, static_cast<uint32_t>(li), nullptr, 0, &n);
                line_clusters.resize(n);
                if (n > 0 && mv_text_layout_get_line_clusters(layout, static_cast<uint32_t>(li), line_clusters.data(),
                                                              n, &n) != MV_OK) {
                    line_clusters.clear();
                }
            }
            size_t next_cl = 0;
            size_t k = 0;
            do {
                const size_t count = std::min<size_t>(starts.size() - k, 255);
                ParaRun pr;
                boxes.clear();
                float x0 = 0.0f;
                float x1 = 0.0f;
                bool any = false;
                for (size_t c = k; c < k + count; ++c) {
                    const size_t c0 = starts[c];
                    const size_t c1 = c + 1 < starts.size() ? starts[c + 1] : end;
                    mv_rect box{};
                    if (layout != nullptr) {
                        while (next_cl < line_clusters.size() && line_clusters[next_cl].byte_end <= c0) {
                            ++next_cl;
                        }
                        if (c0 < t.size() && next_cl < line_clusters.size() &&
                            line_clusters[next_cl].byte_start <= c0) {
                            const mv_text_cluster &tc = line_clusters[next_cl];
                            // The rest of a split cluster takes no width.
                            box = mv_rect{tc.x, line.y, c0 == tc.byte_start ? tc.width : 0.0f, line.height};
                        } else {
                            const float edge = rtl ? line.x : line.x + line.width;
                            box = mv_rect{edge, line.y, 0.0f, line.height};
                        }
                    }
                    if (!any || box.x < x0) {
                        x0 = box.x;
                    }
                    if (!any || box.x + box.width > x1) {
                        x1 = box.x + box.width;
                    }
                    any = true;
                    boxes.push_back(box);
                    pr.chars.push_back(c0);
                    pr.lengths.push_back(static_cast<uint8_t>(c1 - c0));
                    const auto first = c0 < t.size() ? static_cast<unsigned char>(t[c0]) : '\n';
                    const bool space = first == ' ' || first == '\t' || first == '\n';
                    const bool prev_space = c == k || t[starts[c - 1]] == ' ' || t[starts[c - 1]] == '\t';
                    if (!space && prev_space) {
                        pr.words.push_back(static_cast<uint8_t>(c - k));
                    }
                }
                if (!any || layout == nullptr) {
                    x0 = line.x;
                    x1 = x0 + line.width;
                }
                pr.chars.push_back(k + count < starts.size() ? starts[k + count] : end);
                if (layout != nullptr) {
                    for (const mv_rect &box : boxes) {
                        pr.positions.push_back(rtl ? x1 - (box.x + box.width) : box.x - x0);
                        pr.widths.push_back(box.width);
                    }
                }
                const size_t run_begin = count > 0 ? starts[k] : begin;
                pr.run.struct_size = sizeof(mv_a11y_text_run);
                pr.run.direction = rtl ? MV_A11Y_TEXT_RTL : MV_A11Y_TEXT_LTR;
                pr.run.text_length = pr.chars.back() - run_begin;
                pr.run.bounds = mv_rect{x0, line.y, std::max(1.0f, x1 - x0), line.height};
                pr.run.char_count = static_cast<uint32_t>(count);
                pr.run.word_count = static_cast<uint32_t>(pr.words.size());
                if (count == 0) {
                    pr.chars.front() = run_begin;
                }
                para.runs.push_back(std::move(pr));
                k += count;
            } while (k < starts.size());
        }
    }

    // End of the grapheme cluster that starts at `at`, looking at a short
    // window (clusters are short) so a line is scanned in linear time.
    static size_t next_cluster(const char *base, size_t len, size_t at) {
        // ASCII followed by ASCII is a cluster of its own (except CR LF).
        const auto b0 = static_cast<unsigned char>(base[at]);
        if (b0 < 0x80U && (at + 1 == len || (static_cast<unsigned char>(base[at + 1]) < 0x80U &&
                                              !(b0 == '\r' && base[at + 1] == '\n')))) {
            return at + 1;
        }
        size_t window = 32;
        for (;;) {
            const size_t avail = std::min(window, len - at);
            const size_t n = mv_utf8_next_grapheme(base + at, avail, 0);
            if (n < avail || avail == len - at) {
                return at + std::max<size_t>(n, 1);
            }
            window *= 2; // the cluster may go on past the window
        }
    }

    // Byte offset -> (run, character). An offset where one run ends and the
    // next begins belongs to the next run.
    mv_a11y_text_position position_of(size_t offset) const {
        mv_a11y_text_position p{0, 0};
        // Runs are in document order: find the last run starting at or
        // before the offset.
        const auto it = std::upper_bound(runs_.begin(), runs_.end(), offset,
                                         [](size_t o, const RunMap &m) { return o < m.chars.front(); });
        if (it == runs_.begin()) {
            return p;
        }
        const size_t i = static_cast<size_t>(it - runs_.begin()) - 1;
        const std::vector<size_t> &c = runs_[i].chars;
        p.run = static_cast<uint32_t>(i);
        const auto ci = std::upper_bound(c.begin(), c.end(), offset);
        p.character = static_cast<uint32_t>(std::max<std::ptrdiff_t>(0, (ci - c.begin()) - 1));
        return p;
    }
    bool offset_of(mv_a11y_text_position p, size_t &out) const {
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
        mv_a11y_node_set_text_selection(a11y, position_of(anchor_), position_of(caret_));
        window->a11y_dirty = true;
    }

    struct RunMap {
        std::vector<size_t> chars; // document offset of each character, then the run's end
    };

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
    bool runs_published_ = false;
    mv_rect runs_frame_{0.0f, 0.0f, 0.0f, 0.0f};
    float runs_scroll_ = -1.0f;
    Document doc_;
    TextBlock placeholder_block_;
    std::vector<mv_rect> rects_;
};

} // namespace

std::unique_ptr<mv_widget> make_text_area(UiWindow *window) { return std::make_unique<TextArea>(window); }

} // namespace miyov::ui
