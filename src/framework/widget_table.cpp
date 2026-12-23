// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2), Phase 4 widget pack: Table.
//
// A header row of column titles over virtualized rows whose cells come
// from a callback, like ListView: only the rows on screen are asked for
// their text, shaped, painted and published to assistive technology. The
// accessibility tree is a TABLE (its size counts the header row) with a
// header ROW of COLUMN_HEADERs and one ROW of CELLs per visible row, each
// with its row and column index, so screen readers announce "row 12 of
// 1001, column Size". The selected row's current cell is the focused node.

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <new>

namespace miyov::ui {

namespace {

constexpr float kCellPad = 10.0f;

struct Column {
    std::string title;
    float width = 0.0f;  // requested; <= 0 shares the rest
    float x = 0.0f;      // laid out, relative to the table's inner left
    float w = 0.0f;
    TextBlock block;
    mv_a11y_node *node = nullptr; // COLUMN_HEADER
};

struct RowNodes {
    mv_a11y_node *row = nullptr;
    std::vector<mv_a11y_node *> cells;
};

class Table final : public mv_widget {
  public:
    explicit Table(UiWindow *w) : mv_widget(MV_WIDGET_TABLE, w) {}
    ~Table() override {
        drop_pool();
        drop_header();
    }

    uint32_t a11y_role() const override { return MV_A11Y_ROLE_TABLE; }
    bool focusable() const override { return true; }
    bool is_scroller() const override { return true; }
    void default_style(mv_layout_style &st) override {
        st.width = mv_dimension{100.0f, MV_UNIT_PERCENT};
        st.height = mv_dimension{280.0f, MV_UNIT_POINTS};
        st.flex_shrink = 1.0f;
    }
    void on_theme_changed() override {
        cache_.clear();
        for (Column &c : columns_) {
            c.block.reset();
        }
    }

    bool has_value() const override { return true; }
    double get_value() const override { return static_cast<double>(selected_); }
    void set_value(double v, bool from_user) override {
        long n = std::isfinite(v) ? std::lround(v) : -1;
        if (n < -1 || n >= static_cast<long>(count_)) {
            n = -1;
        }
        select(n, from_user);
    }

    // ---- API ------------------------------------------------------------------

    mv_result add_column(const char *title, float width) {
        try {
            Column c;
            c.title = title;
            c.width = std::isfinite(width) ? width : 0.0f;
            columns_.push_back(std::move(c));
        } catch (const std::bad_alloc &) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        cache_.clear();
        drop_pool(); // rows now have one more cell
        sync_header();
        relayout();
        return MV_OK;
    }
    size_t column_count() const { return columns_.size(); }
    size_t current_column() const { return col_; }
    mv_result set_source(size_t rows, mv_table_text_fn fn, void *userdata) {
        count_ = rows;
        fn_ = fn;
        userdata_ = userdata;
        cache_.clear();
        if (selected_ >= static_cast<long>(count_)) {
            selected_ = -1;
            notify_value_binding();
            emit(MV_WIDGET_EVENT_CHANGE);
        }
        s_.content = static_cast<float>(count_) * row_height();
        s_.clamp();
        invalidate();
        update_a11y();
        return MV_OK;
    }
    mv_result scroll_to_row(size_t row) {
        if (row >= count_) {
            return MV_ERROR_INVALID_ARGUMENT;
        }
        ensure_visible(static_cast<long>(row));
        return MV_OK;
    }

    // ---- layout and input ------------------------------------------------------

    void placed_self(mv_point &offset) override {
        (void)offset;
        layout_columns();
        s_.viewport = std::max(0.0f, frame.height - 2.0f - header_height());
        s_.content = static_cast<float>(count_) * row_height();
        if (s_.clamp()) {
            invalidate();
        }
        sync_header();
        sync_rows();
    }

    bool on_wheel(const mv_event_wheel &w, mv_point p) override {
        (void)p;
        if (!s_.can_scroll() || w.delta_y == 0.0f) {
            return false;
        }
        scroll_to(s_.offset - w.delta_y * kWheelStep);
        return true;
    }

    bool on_key(const mv_event_key &k) override {
        if ((k.modifiers & (MV_MOD_ALT | MV_MOD_SUPER | MV_MOD_SHIFT)) != 0U || count_ == 0) {
            return false;
        }
        const bool ctrl = (k.modifiers & MV_MOD_CTRL) != 0U;
        const long page = std::max(1L, static_cast<long>(std::floor(s_.viewport / row_height())) - 1);
        const long last = static_cast<long>(count_) - 1;
        const long cur = selected_;
        if (ctrl) {
            // Ctrl+Home / Ctrl+End: first / last row (Home and End are the
            // first and last cell of the row, as in spreadsheets and grids).
            if (k.keycode == MV_KEY_HOME) {
                select(0, true);
                return true;
            }
            if (k.keycode == MV_KEY_END) {
                select(last, true);
                return true;
            }
            return false;
        }
        switch (k.keycode) {
        case MV_KEY_UP:
            select(cur < 0 ? 0 : std::max(0L, cur - 1), true);
            return true;
        case MV_KEY_DOWN:
            select(cur < 0 ? 0 : std::min(last, cur + 1), true);
            return true;
        case MV_KEY_PAGE_UP:
            select(std::max(0L, (cur < 0 ? 0 : cur) - page), true);
            return true;
        case MV_KEY_PAGE_DOWN:
            select(std::min(last, (cur < 0 ? 0 : cur) + page), true);
            return true;
        case MV_KEY_HOME:
            set_column(0);
            return true;
        case MV_KEY_END:
            set_column(columns_.empty() ? 0 : columns_.size() - 1);
            return true;
        case MV_KEY_LEFT:
            set_column(col_ > 0 ? col_ - 1 : 0);
            return true;
        case MV_KEY_RIGHT:
            set_column(col_ + 1 < columns_.size() ? col_ + 1 : col_);
            return true;
        case MV_KEY_ENTER:
        case MV_KEY_KP_ENTER:
        case MV_KEY_SPACE:
            if (selected_ >= 0) {
                emit(MV_WIDGET_EVENT_ACTIVATE);
            } else {
                select(0, true);
            }
            return true;
        default:
            return false;
        }
    }

    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != MV_MOUSE_LEFT) {
            return false;
        }
        if (s_.over_bar(body(), e.pos)) {
            const bool drag = s_.press(body(), e.pos, std::max(40.0f, s_.viewport - 40.0f));
            scrolled();
            return drag;
        }
        const long row = row_at(e.pos);
        if (row >= 0) {
            const long c = column_at(e.pos.x);
            if (c >= 0) {
                col_ = static_cast<size_t>(c);
            }
            select(row, true);
            sync_rows();
            if (has_focus()) {
                window->sync_a11y_focus();
            }
            if (e.clicks >= 2) {
                emit(MV_WIDGET_EVENT_ACTIVATE);
            }
        }
        return false;
    }
    void on_mouse_drag(const MouseEvent &e) override {
        if (s_.dragging) {
            const float before = s_.offset;
            s_.drag(body(), e.pos.y);
            if (before != s_.offset) {
                scrolled();
            }
        }
    }
    void on_mouse_up(const MouseEvent &e) override {
        (void)e;
        s_.dragging = false;
        invalidate();
    }
    void on_mouse_move(mv_point p) override {
        const bool bar = s_.over_bar(body(), p);
        const long row = bar ? -1 : row_at(p);
        if (row != hot_ || bar != bar_hot_) {
            invalidate_row(hot_);
            hot_ = row;
            bar_hot_ = bar;
            invalidate_row(hot_);
            invalidate(mv_rect{frame.x + frame.width - kScrollBarHit, frame.y, kScrollBarHit, frame.height});
        }
    }
    void on_hover(bool inside) override {
        if (!inside) {
            invalidate_row(hot_);
            hot_ = -1;
            bar_hot_ = false;
        }
        hovered = inside;
    }

    void paint(Painter &p) override {
        const Theme &t = theme();
        const float r = t.control_radius;
        const bool on = is_enabled_in_tree();
        if (has_focus() && window->focus_visible) {
            p.focus_ring(frame, r);
        }
        p.bordered(frame, r, t.surface, t.control_border);
        const mv_rect in = inset(frame, 1.0f, 1.0f);
        const mv_color saved = p.bg;
        // Header.
        const mv_rect head{in.x, in.y, in.width, header_height()};
        const mv_rect head_clip = intersect(head, visible);
        if (!empty(head_clip)) {
            p.push_clip(head_clip);
            p.fill(head, t.control_bg);
            p.fill(mv_rect{head.x, head.y + head.height - 1.0f, head.width, 1.0f}, t.control_border);
            p.bg = t.control_bg;
            for (size_t c = 0; c < columns_.size(); ++c) {
                Column &col = columns_[c];
                col.block.update(text_context(), font(1.0f, MV_FONT_WEIGHT_SEMIBOLD), col.title, -1.0f);
                const mv_rect cell{in.x + col.x, head.y, col.w, head.height - 1.0f};
                const mv_rect clip = intersect(inset(cell, kCellPad * 0.5f, 0.0f), head_clip);
                p.text(col.block,
                       mv_point{cell.x + kCellPad, cell.y + std::round((cell.height - col.block.size().height) * 0.5f)},
                       on ? t.text_secondary : t.text_disabled, &clip);
                if (c + 1 < columns_.size()) {
                    p.fill(mv_rect{cell.x + cell.width - 1.0f, cell.y + 6.0f, 1.0f, cell.height - 12.0f},
                           t.control_border);
                }
            }
            p.pop_clip();
        }
        // Rows.
        const mv_rect b = body();
        const mv_rect clip = intersect(b, visible);
        if (empty(clip)) {
            p.bg = saved;
            return;
        }
        p.push_clip(clip);
        const float rh = row_height();
        mv_font *f = font();
        const mv_rect area = intersect(clip, p.damage);
        const long first = std::max(0L, static_cast<long>(std::floor((area.y - b.y + s_.offset) / rh)));
        const long last = std::min(static_cast<long>(count_),
                                   static_cast<long>(std::ceil((area.y + area.height - b.y + s_.offset) / rh)));
        char small[256];
        std::string big;
        for (long i = first; i < last; ++i) {
            const mv_rect row = row_rect(i);
            const bool sel = i == selected_;
            mv_color fg = on ? t.text : t.text_disabled;
            p.bg = t.surface;
            if (sel) {
                const mv_color fill = has_focus() ? t.selection : mix(t.selection, t.control_pressed, 0.6f);
                p.round(inset(row, 3.0f, 1.0f), r, fill);
                p.bg = fill;
                if (has_focus()) {
                    fg = t.selection_text;
                }
            } else if (i == hot_) {
                p.round(inset(row, 3.0f, 1.0f), r, t.control_hover);
                p.bg = t.control_hover;
            } else if ((i & 1) == 1) {
                const mv_color stripe = mix(t.surface, t.control_bg, 0.5f);
                p.fill(row, stripe);
                p.bg = stripe;
            }
            std::vector<TextBlock> &cells = cache_[static_cast<size_t>(i)];
            if (cells.size() != columns_.size()) {
                cells.clear();
                cells.resize(columns_.size());
            }
            for (size_t c = 0; c < columns_.size(); ++c) {
                const Column &col = columns_[c];
                const mv_rect cell{b.x + col.x, row.y, col.w, rh};
                const char *txt = cell_text(static_cast<size_t>(i), c, small, sizeof(small), big);
                cells[c].update(text_context(), f, txt, -1.0f);
                const mv_rect text_clip = intersect(inset(cell, kCellPad * 0.5f, 0.0f), clip);
                p.text(cells[c],
                       mv_point{cell.x + kCellPad, cell.y + std::round((rh - cells[c].size().height) * 0.5f)}, fg,
                       &text_clip);
                if (sel && c == col_ && has_focus() && window->focus_visible && columns_.size() > 1) {
                    p.outline(inset(cell, 2.0f, 2.0f), fg, 1.0f); // the current cell
                }
            }
        }
        p.bg = saved;
        p.pop_clip();
        // Keep shaped text only for what is on screen.
        const long vis_first = static_cast<long>(std::floor(s_.offset / rh));
        const long vis_last = vis_first + static_cast<long>(std::ceil(s_.viewport / rh)) + 1;
        for (auto it = cache_.begin(); it != cache_.end();) {
            const auto row = static_cast<long>(it->first);
            if (row < vis_first - 2 || row > vis_last + 2) {
                it = cache_.erase(it);
            } else {
                ++it;
            }
        }
    }
    void paint_overlay(Painter &p) override { s_.paint(p, body(), bar_hot_); }

    // ---- accessibility ----------------------------------------------------------

    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y == nullptr) {
            return;
        }
        mv_a11y_node_set_table_size(a11y, static_cast<uint32_t>(std::min<size_t>(count_ + 1, UINT32_MAX - 1)),
                                    static_cast<uint32_t>(columns_.size()));
        sync_header();
        sync_rows();
    }
    mv_a11y_node *a11y_focus_node() override {
        const long first = first_visible();
        if (selected_ >= first && selected_ - first < static_cast<long>(pool_.size())) {
            const RowNodes &rn = pool_[static_cast<size_t>(selected_ - first)];
            if (col_ < rn.cells.size()) {
                return rn.cells[col_];
            }
            return rn.row;
        }
        return a11y;
    }
    bool owns_a11y_node(mv_a11y_node_id id) const override {
        if (mv_widget::owns_a11y_node(id) || (header_ != nullptr && mv_a11y_node_get_id(header_) == id)) {
            return true;
        }
        for (const Column &c : columns_) {
            if (c.node != nullptr && mv_a11y_node_get_id(c.node) == id) {
                return true;
            }
        }
        long row = 0;
        size_t col = 0;
        return find(id, row, col);
    }
    bool on_a11y_action(const A11yAction &a) override {
        long rel = 0;
        size_t col = 0;
        if (!find(a.target, rel, col)) {
            return mv_widget::on_a11y_action(a);
        }
        const long row = first_visible() + rel;
        switch (a.action) {
        case MV_A11Y_ACTION_CLICK:
        case MV_A11Y_ACTION_FOCUS:
            if (a.action == MV_A11Y_ACTION_FOCUS) {
                if (!can_focus()) {
                    return false;
                }
                window->set_focus(this, true);
            }
            if (col != SIZE_MAX) {
                col_ = col;
            }
            select(row, true);
            sync_rows();
            if (has_focus()) {
                window->sync_a11y_focus();
            }
            return true;
        case MV_A11Y_ACTION_SCROLL_INTO_VIEW:
            ensure_visible(row);
            return true;
        default:
            return false;
        }
    }

  private:
    float row_height() const {
        mv_font *f = font();
        mv_font_metrics m{};
        if (f != nullptr) {
            mv_font_get_metrics(f, &m);
        }
        return std::round(std::max(m.line_height, theme().font_size * 1.2f) + 10.0f);
    }
    float header_height() const { return row_height() + 2.0f; }
    mv_rect body() const {
        const mv_rect in = inset(frame, 1.0f, 1.0f);
        const float hh = header_height();
        return mv_rect{in.x, in.y + hh, in.width, std::max(0.0f, in.height - hh)};
    }
    mv_rect row_rect(long row) const {
        const mv_rect b = body();
        const float rh = row_height();
        return mv_rect{b.x, b.y + static_cast<float>(row) * rh - s_.offset, b.width, rh};
    }
    long first_visible() const { return static_cast<long>(std::floor(s_.offset / row_height())); }
    long row_at(mv_point p) const {
        const mv_rect b = body();
        if (!contains(b, p)) {
            return -1;
        }
        const long row = static_cast<long>(std::floor((p.y - b.y + s_.offset) / row_height()));
        return row >= 0 && row < static_cast<long>(count_) ? row : -1;
    }
    long column_at(float x) const {
        const float rel = x - body().x;
        for (size_t c = 0; c < columns_.size(); ++c) {
            if (rel >= columns_[c].x && rel < columns_[c].x + columns_[c].w) {
                return static_cast<long>(c);
            }
        }
        return -1;
    }
    void invalidate_row(long row) {
        if (row >= 0) {
            invalidate(intersect(row_rect(row), body()));
        }
    }
    void layout_columns() {
        const float total = std::max(0.0f, frame.width - 2.0f - kScrollBarHit);
        float fixed = 0.0f;
        size_t shared = 0;
        for (const Column &c : columns_) {
            if (c.width > 0.0f) {
                fixed += c.width;
            } else {
                ++shared;
            }
        }
        const float each = shared > 0 ? std::max(48.0f, (total - fixed) / static_cast<float>(shared)) : 0.0f;
        float x = 0.0f;
        for (Column &c : columns_) {
            c.x = x;
            c.w = std::round(c.width > 0.0f ? c.width : each);
            x += c.w;
        }
    }
    const char *cell_text(size_t row, size_t col, char *small, size_t small_size, std::string &big) const {
        small[0] = '\0';
        if (fn_ == nullptr) {
            return small;
        }
        const size_t n = fn_(row, col, small, small_size, userdata_);
        if (n < small_size) {
            return small;
        }
        big.assign(n + 1, '\0');
        fn_(row, col, big.data(), big.size(), userdata_);
        big.resize(n);
        return big.c_str();
    }
    void set_column(size_t c) {
        if (columns_.empty() || c == col_) {
            return;
        }
        col_ = c;
        if (selected_ < 0) {
            select(0, true);
        }
        invalidate_row(selected_);
        sync_rows();
        if (has_focus()) {
            window->sync_a11y_focus();
        }
    }
    void select(long row, bool from_user) {
        (void)from_user;
        if (row == selected_) {
            if (row >= 0) {
                ensure_visible(row);
            }
            return;
        }
        invalidate_row(selected_);
        selected_ = row;
        invalidate_row(selected_);
        if (row >= 0) {
            ensure_visible(row);
        }
        sync_rows();
        if (has_focus()) {
            window->sync_a11y_focus();
        }
        notify_value_binding();
        emit(MV_WIDGET_EVENT_CHANGE);
    }
    void ensure_visible(long row) {
        if (s_.viewport <= 0.0f) {
            return;
        }
        const float rh = row_height();
        const float top = static_cast<float>(row) * rh;
        if (top < s_.offset) {
            scroll_to(top);
        } else if (top + rh > s_.offset + s_.viewport) {
            scroll_to(top + rh - s_.viewport);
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
        sync_rows();
        if (has_focus()) {
            window->sync_a11y_focus();
        }
    }

    // pool_ index and column of a row or cell node (column SIZE_MAX: the row).
    bool find(mv_a11y_node_id id, long &rel, size_t &col) const {
        for (size_t j = 0; j < pool_.size(); ++j) {
            if (mv_a11y_node_get_id(pool_[j].row) == id) {
                rel = static_cast<long>(j);
                col = SIZE_MAX;
                return true;
            }
            for (size_t c = 0; c < pool_[j].cells.size(); ++c) {
                if (mv_a11y_node_get_id(pool_[j].cells[c]) == id) {
                    rel = static_cast<long>(j);
                    col = c;
                    return true;
                }
            }
        }
        return false;
    }
    void sync_header() {
        if (a11y == nullptr) {
            return;
        }
        if (header_ == nullptr) {
            if (mv_a11y_node_add_child(a11y, MV_A11Y_ROLE_ROW, &header_) != MV_OK) {
                return;
            }
            window->register_node(this, header_);
        }
        mv_a11y_node_set_table_index(header_, 0, MV_A11Y_NO_INDEX);
        const mv_rect in = inset(frame, 1.0f, 1.0f);
        const float hh = header_height();
        if (placed) {
            const mv_rect hb{in.x, in.y, in.width, hh};
            mv_a11y_node_set_bounds(header_, &hb);
        }
        for (size_t c = 0; c < columns_.size(); ++c) {
            Column &col = columns_[c];
            if (col.node == nullptr) {
                if (mv_a11y_node_add_child(header_, MV_A11Y_ROLE_COLUMN_HEADER, &col.node) != MV_OK) {
                    break;
                }
                window->register_node(this, col.node);
            }
            mv_a11y_node_set_label(col.node, col.title.c_str());
            mv_a11y_node_set_table_index(col.node, 0, static_cast<uint32_t>(c));
            mv_a11y_node_set_state(col.node, is_shown_in_tree() ? 0U : static_cast<uint32_t>(MV_A11Y_STATE_HIDDEN));
            if (placed) {
                const mv_rect cb{in.x + col.x, in.y, col.w, hh};
                mv_a11y_node_set_bounds(col.node, &cb);
            }
        }
        window->a11y_dirty = true;
    }
    void sync_rows() {
        if (a11y == nullptr || !placed) {
            return;
        }
        const float rh = row_height();
        const long first = first_visible();
        const long vis = count_ == 0 ? 0
                                     : std::min(static_cast<long>(count_) - first,
                                                static_cast<long>(std::ceil((s_.offset + s_.viewport) / rh)) - first);
        const size_t want = static_cast<size_t>(std::max(0L, vis));
        while (pool_.size() > want) {
            drop_row(pool_.back());
            pool_.pop_back();
        }
        while (pool_.size() < want) {
            RowNodes rn;
            if (mv_a11y_node_add_child(a11y, MV_A11Y_ROLE_ROW, &rn.row) != MV_OK) {
                break;
            }
            mv_a11y_node_add_action(rn.row, MV_A11Y_ACTION_CLICK);
            mv_a11y_node_add_action(rn.row, MV_A11Y_ACTION_SCROLL_INTO_VIEW);
            window->register_node(this, rn.row);
            for (size_t c = 0; c < columns_.size(); ++c) {
                mv_a11y_node *cell = nullptr;
                if (mv_a11y_node_add_child(rn.row, MV_A11Y_ROLE_CELL, &cell) != MV_OK) {
                    break;
                }
                mv_a11y_node_add_action(cell, MV_A11Y_ACTION_CLICK);
                window->register_node(this, cell);
                rn.cells.push_back(cell);
            }
            pool_.push_back(std::move(rn));
        }
        const mv_rect b = body();
        char small[256];
        std::string big;
        std::string row_label;
        for (size_t j = 0; j < pool_.size(); ++j) {
            const auto row = static_cast<size_t>(first) + j;
            const RowNodes &rn = pool_[j];
            const auto row_index = static_cast<uint32_t>(std::min<size_t>(row + 1, UINT32_MAX - 1));
            row_label.clear();
            for (size_t c = 0; c < rn.cells.size(); ++c) {
                const char *txt = cell_text(row, c, small, sizeof(small), big);
                mv_a11y_node_set_label(rn.cells[c], txt);
                mv_a11y_node_set_table_index(rn.cells[c], row_index, static_cast<uint32_t>(c));
                uint32_t cst = MV_A11Y_STATE_FOCUSABLE;
                if (static_cast<long>(row) == selected_ && c == col_) {
                    cst |= MV_A11Y_STATE_SELECTED;
                }
                if (!is_shown_in_tree()) {
                    cst |= MV_A11Y_STATE_HIDDEN;
                }
                mv_a11y_node_set_state(rn.cells[c], cst);
                const Column &col = columns_[c];
                const mv_rect cb = intersect(mv_rect{b.x + col.x, b.y + static_cast<float>(row) * rh - s_.offset, col.w, rh}, b);
                mv_a11y_node_set_bounds(rn.cells[c], &cb);
                if (c > 0) {
                    row_label += ", ";
                }
                row_label += txt;
            }
            mv_a11y_node_set_label(rn.row, row_label.c_str());
            mv_a11y_node_set_table_index(rn.row, row_index, MV_A11Y_NO_INDEX);
            const mv_rect rb = intersect(row_rect(static_cast<long>(row)), b);
            mv_a11y_node_set_bounds(rn.row, &rb);
            uint32_t st = MV_A11Y_STATE_FOCUSABLE;
            if (static_cast<long>(row) == selected_) {
                st |= MV_A11Y_STATE_SELECTED;
            }
            if (!is_shown_in_tree()) {
                st |= MV_A11Y_STATE_HIDDEN;
            }
            mv_a11y_node_set_state(rn.row, st);
        }
        window->a11y_dirty = true;
    }
    void drop_row(RowNodes &rn) {
        for (mv_a11y_node *c : rn.cells) {
            window->unregister_node(c);
        }
        window->unregister_node(rn.row);
        mv_a11y_node_remove(rn.row); // and its cells
        rn.cells.clear();
    }
    void drop_pool() {
        for (RowNodes &rn : pool_) {
            drop_row(rn);
        }
        pool_.clear();
        if (window != nullptr) {
            window->a11y_dirty = true;
        }
    }
    void drop_header() {
        for (Column &c : columns_) {
            if (c.node != nullptr) {
                window->unregister_node(c.node);
                c.node = nullptr;
            }
        }
        if (header_ != nullptr) {
            window->unregister_node(header_);
            mv_a11y_node_remove(header_);
            header_ = nullptr;
        }
    }

    std::vector<Column> columns_;
    size_t count_ = 0;
    mv_table_text_fn fn_ = nullptr;
    void *userdata_ = nullptr;
    long selected_ = -1;
    size_t col_ = 0;
    long hot_ = -1;
    bool bar_hot_ = false;
    Scroller s_;
    std::map<size_t, std::vector<TextBlock>> cache_;
    mv_a11y_node *header_ = nullptr;
    std::vector<RowNodes> pool_;
};

} // namespace

std::unique_ptr<mv_widget> make_table(UiWindow *window) { return std::make_unique<Table>(window); }

mv_result table_add_column(mv_widget *table, const char *title, float width) {
    return static_cast<Table *>(table)->add_column(title, width);
}
size_t table_column_count(const mv_widget *table) { return static_cast<const Table *>(table)->column_count(); }
mv_result table_set_source(mv_widget *table, size_t rows, mv_table_text_fn fn, void *userdata) {
    return static_cast<Table *>(table)->set_source(rows, fn, userdata);
}
mv_result table_scroll_to(mv_widget *table, size_t row) { return static_cast<Table *>(table)->scroll_to_row(row); }
size_t table_current_column(const mv_widget *table) { return static_cast<const Table *>(table)->current_column(); }

} // namespace miyov::ui
