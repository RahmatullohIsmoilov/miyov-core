// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-ui (Layer 2), Phase 4 widget pack: TreeView.
//
// Nodes live in a flat table keyed by id; the rows on screen come from a
// flattened list of the visible (expanded) nodes, rebuilt only when the
// shape of the tree changes. Like ListView, only the rows inside the
// viewport are shaped, painted and published to assistive technology, as
// TREE_ITEM nodes with their level, their place among their siblings and
// their expanded state, so a tree of 100,000 nodes costs one screenful.

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <new>
#include <unordered_map>

namespace vexel::ui {

namespace {

constexpr float kIndent = 18.0f;

struct TreeNode {
    uint32_t id = 0;
    uint32_t parent = 0;
    std::string text;
    std::vector<uint32_t> children;
    bool expanded = false;
};

struct Row {
    uint32_t id = 0;
    uint32_t level = 1;  // 1 = top level
    uint32_t pos = 1;    // among its siblings, from 1
    uint32_t setsize = 1;
};

class TreeView final : public vx_widget {
  public:
    explicit TreeView(UiWindow *w) : vx_widget(VX_WIDGET_TREE_VIEW, w) {}
    ~TreeView() override { drop_pool(); }

    uint32_t a11y_role() const override { return VX_A11Y_ROLE_TREE; }
    bool focusable() const override { return true; }
    bool is_scroller() const override { return true; }
    void default_style(vx_layout_style &st) override {
        st.width = vx_dimension{320.0f, VX_UNIT_POINTS};
        st.height = vx_dimension{280.0f, VX_UNIT_POINTS};
        st.flex_shrink = 1.0f;
    }
    void on_theme_changed() override { cache_.clear(); }

    bool has_value() const override { return true; }
    double get_value() const override { return static_cast<double>(selected_); }
    void set_value(double v, bool from_user) override {
        const auto id = std::isfinite(v) && v >= 0.0 && v <= 4294967295.0 ? static_cast<uint32_t>(v) : 0U;
        if (id != 0U && nodes_.count(id) == 0U) {
            return;
        }
        if (id != 0U) {
            reveal(id);
        }
        select(id, from_user);
    }

    // ---- API ------------------------------------------------------------------

    vx_result add(uint32_t parent_id, const char *label, uint32_t *out_id) {
        if (parent_id != 0U && nodes_.count(parent_id) == 0U) {
            return VX_ERROR_NOT_FOUND;
        }
        if (next_id_ == 0U) {
            return VX_ERROR_LIMIT_REACHED; // ids are never reused
        }
        try {
            TreeNode n;
            n.id = next_id_;
            n.parent = parent_id;
            n.text = label;
            (parent_id == 0U ? top_ : nodes_[parent_id].children).push_back(n.id);
            nodes_.emplace(n.id, std::move(n));
        } catch (const std::bad_alloc &) {
            return VX_ERROR_OUT_OF_MEMORY;
        }
        if (out_id != nullptr) {
            *out_id = next_id_;
        }
        ++next_id_;
        if (parent_id == 0U || is_visible_node(parent_id)) {
            shape_changed();
        } else {
            sync_rows(); // a collapsed parent's EXPANDABLE state may change
        }
        return VX_OK;
    }
    vx_result remove(uint32_t id) {
        auto it = nodes_.find(id);
        if (it == nodes_.end()) {
            return VX_ERROR_NOT_FOUND;
        }
        const uint32_t owner = it->second.parent;
        std::vector<uint32_t> &siblings = owner == 0U ? top_ : nodes_[owner].children;
        siblings.erase(std::remove(siblings.begin(), siblings.end(), id), siblings.end());
        bool lost_selection = false;
        erase_subtree(id, lost_selection);
        rows_dirty_ = true;
        if (lost_selection) {
            select(owner, false);
        }
        shape_changed();
        return VX_OK;
    }
    vx_result clear() {
        nodes_.clear();
        top_.clear();
        rows_dirty_ = true;
        cache_.clear();
        const bool had = selected_ != 0U;
        selected_ = 0;
        shape_changed();
        if (had) {
            notify_value_binding();
            emit(VX_WIDGET_ON_CHANGE);
        }
        return VX_OK;
    }
    vx_result set_text(uint32_t id, const char *label) {
        auto it = nodes_.find(id);
        if (it == nodes_.end()) {
            return VX_ERROR_NOT_FOUND;
        }
        it->second.text = label;
        cache_.erase(id);
        invalidate();
        sync_rows();
        return VX_OK;
    }
    size_t get_text(uint32_t id, char *buffer, size_t size) const {
        auto it = nodes_.find(id);
        if (it == nodes_.end()) {
            if (buffer != nullptr && size > 0) {
                buffer[0] = '\0';
            }
            return 0;
        }
        return copy_out(it->second.text, buffer, size);
    }
    vx_result set_expanded(uint32_t id, bool expanded) {
        auto it = nodes_.find(id);
        if (it == nodes_.end()) {
            return VX_ERROR_NOT_FOUND;
        }
        if (it->second.expanded != expanded) {
            it->second.expanded = expanded;
            rows_dirty_ = true;
            if (!expanded && selected_ != 0U && is_descendant(selected_, id)) {
                select(id, false); // the selection would vanish: it moves up
            }
            shape_changed();
        }
        return VX_OK;
    }
    bool is_expanded(uint32_t id) const {
        auto it = nodes_.find(id);
        return it != nodes_.end() && it->second.expanded;
    }
    size_t count() const { return nodes_.size(); }
    vx_result scroll_to(uint32_t id) {
        if (nodes_.count(id) == 0U) {
            return VX_ERROR_NOT_FOUND;
        }
        reveal(id);
        ensure_visible(row_of(id));
        return VX_OK;
    }

    // ---- layout and input ------------------------------------------------------

    void placed_self(vx_point &offset) override {
        (void)offset;
        rebuild_rows();
        s_.viewport = frame.height - 2.0f;
        s_.content = static_cast<float>(rows_.size()) * row_height();
        if (s_.clamp()) {
            invalidate();
        }
        sync_rows();
    }

    bool on_wheel(const vx_event_wheel &w, vx_point p) override {
        (void)p;
        if (!s_.can_scroll() || w.delta_y == 0.0f) {
            return false;
        }
        scroll_to_offset(s_.offset - w.delta_y * kWheelStep);
        return true;
    }

    bool on_key(const vx_event_key &k) override {
        if ((k.modifiers & (VX_MOD_CTRL | VX_MOD_ALT | VX_MOD_SUPER)) != 0U) {
            return false;
        }
        rebuild_rows();
        if (rows_.empty()) {
            return false;
        }
        const long last = static_cast<long>(rows_.size()) - 1;
        const long cur = selected_ != 0U ? row_of(selected_) : -1;
        const long page = std::max(1L, static_cast<long>(std::floor(s_.viewport / row_height())) - 1);
        auto go = [&](long r) { select(rows_[static_cast<size_t>(std::clamp(r, 0L, last))].id, true); };
        switch (k.keycode) {
        case VX_KEY_UP:
            go(cur < 0 ? 0 : cur - 1);
            return true;
        case VX_KEY_DOWN:
            go(cur < 0 ? 0 : cur + 1);
            return true;
        case VX_KEY_PAGE_UP:
            go((cur < 0 ? 0 : cur) - page);
            return true;
        case VX_KEY_PAGE_DOWN:
            go((cur < 0 ? 0 : cur) + page);
            return true;
        case VX_KEY_HOME:
            go(0);
            return true;
        case VX_KEY_END:
            go(last);
            return true;
        case VX_KEY_RIGHT:
        case VX_KEY_KP_ADD:
            if (cur < 0) {
                go(0);
            } else if (const TreeNode &n = nodes_.at(selected_); !n.children.empty()) {
                if (!n.expanded) {
                    toggle(selected_, true);
                } else if (k.keycode == VX_KEY_RIGHT) {
                    select(n.children.front(), true);
                }
            }
            return true;
        case VX_KEY_LEFT:
        case VX_KEY_KP_SUBTRACT:
            if (cur < 0) {
                go(0);
            } else if (const TreeNode &n = nodes_.at(selected_); n.expanded && !n.children.empty()) {
                toggle(selected_, true);
            } else if (n.parent != 0U && k.keycode == VX_KEY_LEFT) {
                select(n.parent, true);
            }
            return true;
        case VX_KEY_KP_MULTIPLY:
            expand_siblings();
            return true;
        case VX_KEY_ENTER:
        case VX_KEY_KP_ENTER:
        case VX_KEY_SPACE:
            if (cur >= 0) {
                if (k.keycode == VX_KEY_SPACE && !nodes_.at(selected_).children.empty()) {
                    toggle(selected_, true);
                } else {
                    emit(VX_WIDGET_ON_ACTIVATE);
                }
            } else {
                go(0);
            }
            return true;
        default:
            break;
        }
        return false;
    }
    bool on_text(const char *utf8) override {
        // "*" (any layout) expands all siblings, as in Windows and GTK trees.
        if (utf8 != nullptr && utf8[0] == '*' && utf8[1] == '\0') {
            expand_siblings();
            return true;
        }
        return false;
    }

    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != VX_MOUSE_LEFT) {
            return false;
        }
        if (s_.over_bar(inner(), e.pos)) {
            const bool drag = s_.press(inner(), e.pos, std::max(40.0f, s_.viewport - 40.0f));
            scrolled();
            return drag;
        }
        const long row = row_at(e.pos);
        if (row < 0) {
            return false;
        }
        const Row &r = rows_[static_cast<size_t>(row)];
        const TreeNode &n = nodes_.at(r.id);
        const vx_rect rr = row_rect(row);
        const float chevron_x = rr.x + 4.0f + static_cast<float>(r.level - 1) * kIndent;
        const bool on_chevron = !n.children.empty() && e.pos.x >= chevron_x && e.pos.x < chevron_x + kIndent;
        const uint32_t id = r.id;
        select(id, true);
        if (on_chevron || (e.clicks >= 2 && !n.children.empty())) {
            toggle(id, true);
        } else if (e.clicks >= 2) {
            emit(VX_WIDGET_ON_ACTIVATE);
        }
        return false;
    }
    void on_mouse_drag(const MouseEvent &e) override {
        if (s_.dragging) {
            const float before = s_.offset;
            s_.drag(inner(), e.pos.y);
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
    void on_mouse_move(vx_point p) override {
        const bool bar = s_.over_bar(inner(), p);
        const long row = bar ? -1 : row_at(p);
        if (row != hot_ || bar != bar_hot_) {
            invalidate_row(hot_);
            hot_ = row;
            bar_hot_ = bar;
            invalidate_row(hot_);
            invalidate(vx_rect{frame.x + frame.width - kScrollBarHit, frame.y, kScrollBarHit, frame.height});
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
        rebuild_rows();
        if (has_focus() && window->focus_visible) {
            p.focus_ring(frame, r);
        }
        p.bordered(frame, r, t.surface, t.control_border);
        const vx_rect in = inner();
        const vx_rect clip = intersect(in, visible);
        if (empty(clip)) {
            return;
        }
        p.push_clip(clip);
        const vx_color saved = p.bg;
        const float rh = row_height();
        const vx_rect area = intersect(clip, p.damage);
        const long first = std::max(0L, static_cast<long>(std::floor((area.y - in.y + s_.offset) / rh)));
        const long last = std::min(static_cast<long>(rows_.size()),
                                   static_cast<long>(std::ceil((area.y + area.height - in.y + s_.offset) / rh)));
        const bool on = is_enabled_in_tree();
        for (long i = first; i < last; ++i) {
            const Row &row = rows_[static_cast<size_t>(i)];
            const TreeNode &n = nodes_.at(row.id);
            const vx_rect rr = row_rect(i);
            const bool sel = row.id == selected_;
            vx_color fg = on ? t.text : t.text_disabled;
            vx_color fg2 = on ? t.text_secondary : t.text_disabled;
            p.bg = t.surface;
            if (sel) {
                const vx_color fill = has_focus() ? t.selection : mix(t.selection, t.control_pressed, 0.6f);
                p.round(inset(rr, 3.0f, 1.0f), r, fill);
                p.bg = fill;
                if (has_focus()) {
                    fg = t.selection_text;
                    fg2 = t.selection_text;
                }
            } else if (i == hot_) {
                p.round(inset(rr, 3.0f, 1.0f), r, t.control_hover);
                p.bg = t.control_hover;
            }
            const float x = rr.x + 4.0f + static_cast<float>(row.level - 1) * kIndent;
            if (!n.children.empty()) {
                p.icon(n.expanded ? Icon::ChevronDown : Icon::ChevronRight,
                       vx_point{x + kIndent * 0.5f, rr.y + rh * 0.5f}, fg2);
            }
            TextBlock &block = cache_[row.id];
            block.update(text_context(), font(), n.text, -1.0f);
            const vx_size s = block.size();
            const vx_rect text_clip = intersect(inset(rr, 4.0f, 0.0f), clip);
            p.text(block, vx_point{x + kIndent + 4.0f, rr.y + std::round((rh - s.height) * 0.5f)}, fg, &text_clip);
        }
        p.bg = saved;
        p.pop_clip();
        // Keep shaped text only for what is on screen.
        if (cache_.size() > 4 * static_cast<size_t>(std::ceil(s_.viewport / rh) + 4.0f)) {
            const long vf = std::max(0L, static_cast<long>(std::floor(s_.offset / rh)) - 2);
            const long vl = std::min(static_cast<long>(rows_.size()), vf + static_cast<long>(std::ceil(s_.viewport / rh)) + 4);
            std::unordered_map<uint32_t, TextBlock> keep;
            for (long i = vf; i < vl; ++i) {
                const uint32_t id = rows_[static_cast<size_t>(i)].id;
                if (auto it = cache_.find(id); it != cache_.end()) {
                    keep.emplace(id, std::move(it->second));
                }
            }
            cache_.swap(keep);
        }
    }
    void paint_overlay(Painter &p) override { s_.paint(p, inner(), bar_hot_); }

    // ---- accessibility ----------------------------------------------------------

    void update_a11y() override {
        vx_widget::update_a11y();
        sync_rows();
    }
    vx_a11y_node *a11y_focus_node() override {
        const long row = selected_ != 0U ? row_of(selected_) : -1;
        const long first = first_visible();
        if (row >= first && row - first < static_cast<long>(pool_.size())) {
            return pool_[static_cast<size_t>(row - first)];
        }
        return a11y;
    }
    bool owns_a11y_node(vx_a11y_node_id id) const override {
        if (vx_widget::owns_a11y_node(id)) {
            return true;
        }
        return std::any_of(pool_.begin(), pool_.end(), [id](vx_a11y_node *n) { return vx_a11y_node_get_id(n) == id; });
    }
    bool on_a11y_action(const A11yAction &a) override {
        const long first = first_visible();
        for (size_t j = 0; j < pool_.size(); ++j) {
            if (vx_a11y_node_get_id(pool_[j]) != a.target) {
                continue;
            }
            const auto row = static_cast<size_t>(first) + j;
            if (row >= rows_.size()) {
                return false;
            }
            const uint32_t id = rows_[row].id;
            switch (a.action) {
            case VX_A11Y_ACTION_CLICK:
                select(id, true);
                return true;
            case VX_A11Y_ACTION_FOCUS:
                if (can_focus()) {
                    window->set_focus(this, true);
                    select(id, true);
                    return true;
                }
                return false;
            case VX_A11Y_ACTION_EXPAND:
            case VX_A11Y_ACTION_COLLAPSE:
                if (!nodes_.at(id).children.empty()) {
                    if (nodes_.at(id).expanded != (a.action == VX_A11Y_ACTION_EXPAND)) {
                        toggle(id, true);
                    }
                    return true;
                }
                return false;
            case VX_A11Y_ACTION_SCROLL_INTO_VIEW:
                ensure_visible(static_cast<long>(row));
                return true;
            default:
                return false;
            }
        }
        return vx_widget::on_a11y_action(a);
    }

  private:
    vx_rect inner() const { return inset(frame, 1.0f, 1.0f); }
    float row_height() const {
        vx_font *f = font();
        vx_font_metrics m{};
        if (f != nullptr) {
            vx_font_get_metrics(f, &m);
        }
        return std::round(std::max(m.line_height, theme().font_size * 1.2f) + 10.0f);
    }
    vx_rect row_rect(long row) const {
        const vx_rect in = inner();
        const float rh = row_height();
        return vx_rect{in.x, in.y + static_cast<float>(row) * rh - s_.offset, in.width, rh};
    }
    long first_visible() const { return static_cast<long>(std::floor(s_.offset / row_height())); }
    long row_at(vx_point p) {
        rebuild_rows();
        const vx_rect in = inner();
        if (!contains(in, p)) {
            return -1;
        }
        const long row = static_cast<long>(std::floor((p.y - in.y + s_.offset) / row_height()));
        return row >= 0 && row < static_cast<long>(rows_.size()) ? row : -1;
    }
    long row_of(uint32_t id) {
        rebuild_rows();
        if (auto it = row_index_.find(id); it != row_index_.end()) {
            return static_cast<long>(it->second);
        }
        return -1;
    }
    void invalidate_row(long row) {
        if (row >= 0) {
            invalidate(row_rect(row));
        }
    }

    bool is_descendant(uint32_t id, uint32_t ancestor) const {
        for (auto it = nodes_.find(id); it != nodes_.end() && it->second.parent != 0U;
             it = nodes_.find(it->second.parent)) {
            if (it->second.parent == ancestor) {
                return true;
            }
        }
        return false;
    }
    // Shown in the flattened list: every ancestor expanded.
    bool is_visible_node(uint32_t id) const {
        for (auto it = nodes_.find(id); it != nodes_.end() && it->second.parent != 0U;) {
            it = nodes_.find(it->second.parent);
            if (it == nodes_.end() || !it->second.expanded) {
                return false;
            }
        }
        return true;
    }
    void reveal(uint32_t id) {
        bool changed = false;
        for (auto it = nodes_.find(id); it != nodes_.end() && it->second.parent != 0U;) {
            it = nodes_.find(it->second.parent);
            if (it != nodes_.end() && !it->second.expanded) {
                it->second.expanded = true;
                changed = true;
            }
        }
        if (changed) {
            shape_changed();
        }
    }
    void erase_subtree(uint32_t id, bool &lost_selection) {
        auto it = nodes_.find(id);
        if (it == nodes_.end()) {
            return;
        }
        const std::vector<uint32_t> kids = it->second.children;
        for (uint32_t c : kids) {
            erase_subtree(c, lost_selection);
        }
        if (selected_ == id) {
            lost_selection = true;
        }
        cache_.erase(id);
        nodes_.erase(id);
    }
    void shape_changed() {
        rows_dirty_ = true;
        relayout(); // placed_self recomputes the content height
        invalidate();
    }
    void rebuild_rows() {
        if (!rows_dirty_) {
            return;
        }
        rows_dirty_ = false;
        rows_.clear();
        row_index_.clear();
        // Iterative depth-first walk (deep trees must not overflow the stack).
        struct Frame {
            const std::vector<uint32_t> *list;
            size_t next;
            uint32_t level;
        };
        std::vector<Frame> stack;
        stack.push_back(Frame{&top_, 0, 1});
        while (!stack.empty()) {
            Frame &f = stack.back();
            if (f.next >= f.list->size()) {
                stack.pop_back();
                continue;
            }
            const size_t i = f.next++;
            const uint32_t id = (*f.list)[i];
            Row r;
            r.id = id;
            r.level = f.level;
            r.pos = static_cast<uint32_t>(i + 1);
            r.setsize = static_cast<uint32_t>(f.list->size());
            row_index_[id] = rows_.size();
            rows_.push_back(r);
            const TreeNode &n = nodes_.at(id);
            if (n.expanded && !n.children.empty()) {
                const uint32_t level = f.level + 1;
                stack.push_back(Frame{&n.children, 0, level});
            }
        }
        s_.content = static_cast<float>(rows_.size()) * row_height();
        s_.clamp();
    }

    void toggle(uint32_t id, bool from_user) {
        (void)from_user;
        TreeNode &n = nodes_.at(id);
        n.expanded = !n.expanded;
        rows_dirty_ = true;
        if (!n.expanded && selected_ != 0U && is_descendant(selected_, id)) {
            select(id, true);
        }
        shape_changed();
        rebuild_rows();
        sync_rows();
        if (has_focus()) {
            window->sync_a11y_focus();
        }
    }
    void expand_siblings() {
        if (selected_ == 0U) {
            return;
        }
        const uint32_t owner = nodes_.at(selected_).parent;
        const std::vector<uint32_t> &sibs = owner == 0U ? top_ : nodes_.at(owner).children;
        for (uint32_t s : sibs) {
            TreeNode &n = nodes_.at(s);
            if (!n.children.empty()) {
                n.expanded = true;
            }
        }
        shape_changed();
        rebuild_rows();
        sync_rows();
    }
    void select(uint32_t id, bool from_user) {
        (void)from_user;
        if (id == selected_) {
            if (id != 0U) {
                ensure_visible(row_of(id));
            }
            return;
        }
        invalidate_row(selected_ != 0U ? row_of(selected_) : -1);
        selected_ = id;
        const long row = id != 0U ? row_of(id) : -1;
        invalidate_row(row);
        if (row >= 0) {
            ensure_visible(row);
        }
        sync_rows();
        if (has_focus()) {
            window->sync_a11y_focus();
        }
        notify_value_binding();
        emit(VX_WIDGET_ON_CHANGE);
    }
    void ensure_visible(long row) {
        if (row < 0) {
            return;
        }
        const float rh = row_height();
        const float top = static_cast<float>(row) * rh;
        if (s_.viewport <= 0.0f) {
            return; // not laid out yet
        }
        if (top < s_.offset) {
            scroll_to_offset(top);
        } else if (top + rh > s_.offset + s_.viewport) {
            scroll_to_offset(top + rh - s_.viewport);
        }
    }
    void scroll_to_offset(float y) {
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

    void sync_rows() {
        if (a11y == nullptr || !placed) {
            return;
        }
        rebuild_rows();
        const float rh = row_height();
        const long first = first_visible();
        const long total = static_cast<long>(rows_.size());
        const long vis = total == 0 ? 0
                                    : std::min(total - first,
                                               static_cast<long>(std::ceil((s_.offset + s_.viewport) / rh)) - first);
        const size_t want = static_cast<size_t>(std::max(0L, vis));
        while (pool_.size() > want) {
            window->unregister_node(pool_.back());
            vx_a11y_node_remove(pool_.back());
            pool_.pop_back();
        }
        while (pool_.size() < want) {
            vx_a11y_node *n = nullptr;
            if (vx_a11y_node_add_child(a11y, VX_A11Y_ROLE_TREE_ITEM, &n) != VX_OK) {
                break;
            }
            vx_a11y_node_add_action(n, VX_A11Y_ACTION_CLICK);
            vx_a11y_node_add_action(n, VX_A11Y_ACTION_SCROLL_INTO_VIEW);
            // Rows are reused as the tree scrolls: leaves ignore these.
            vx_a11y_node_add_action(n, VX_A11Y_ACTION_EXPAND);
            vx_a11y_node_add_action(n, VX_A11Y_ACTION_COLLAPSE);
            pool_.push_back(n);
            window->register_node(this, n);
        }
        const vx_rect in = inner();
        for (size_t j = 0; j < pool_.size(); ++j) {
            const Row &r = rows_[static_cast<size_t>(first) + j];
            const TreeNode &tn = nodes_.at(r.id);
            vx_a11y_node *n = pool_[j];
            vx_a11y_node_set_label(n, tn.text.c_str());
            const vx_rect b = intersect(row_rect(first + static_cast<long>(j)), in);
            vx_a11y_node_set_bounds(n, &b);
            uint32_t st = VX_A11Y_STATE_FOCUSABLE;
            if (r.id == selected_) {
                st |= VX_A11Y_STATE_SELECTED;
            }
            if (!tn.children.empty()) {
                st |= VX_A11Y_STATE_EXPANDABLE;
                if (tn.expanded) {
                    st |= VX_A11Y_STATE_EXPANDED;
                }
            }
            if (!is_enabled_in_tree()) {
                st |= VX_A11Y_STATE_DISABLED;
            }
            if (!is_shown_in_tree()) {
                st |= VX_A11Y_STATE_HIDDEN;
            }
            vx_a11y_node_set_state(n, st);
            vx_a11y_node_set_level(n, r.level);
            vx_a11y_node_set_position_in_set(n, r.pos, r.setsize);
        }
        window->a11y_dirty = true;
    }
    void drop_pool() {
        for (vx_a11y_node *n : pool_) {
            window->unregister_node(n);
            vx_a11y_node_remove(n);
        }
        pool_.clear();
    }

    std::unordered_map<uint32_t, TreeNode> nodes_;
    std::vector<uint32_t> top_;
    uint32_t next_id_ = 1;
    uint32_t selected_ = 0;
    std::vector<Row> rows_;
    std::unordered_map<uint32_t, size_t> row_index_;
    bool rows_dirty_ = true;
    long hot_ = -1;
    bool bar_hot_ = false;
    Scroller s_;
    std::unordered_map<uint32_t, TextBlock> cache_;
    std::vector<vx_a11y_node *> pool_;
};

} // namespace

std::unique_ptr<vx_widget> make_tree_view(UiWindow *window) { return std::make_unique<TreeView>(window); }

vx_result tree_view_add_node(vx_widget *tree, uint32_t parent, const char *text, uint32_t *out_id) {
    return static_cast<TreeView *>(tree)->add(parent, text, out_id);
}
vx_result tree_view_remove_node(vx_widget *tree, uint32_t id) { return static_cast<TreeView *>(tree)->remove(id); }
vx_result tree_view_clear(vx_widget *tree) { return static_cast<TreeView *>(tree)->clear(); }
vx_result tree_view_set_node_text(vx_widget *tree, uint32_t id, const char *text) {
    return static_cast<TreeView *>(tree)->set_text(id, text);
}
size_t tree_view_get_node_text(const vx_widget *tree, uint32_t id, char *buffer, size_t size) {
    return static_cast<const TreeView *>(tree)->get_text(id, buffer, size);
}
vx_result tree_view_set_expanded(vx_widget *tree, uint32_t id, bool expanded) {
    return static_cast<TreeView *>(tree)->set_expanded(id, expanded);
}
bool tree_view_is_expanded(const vx_widget *tree, uint32_t id) {
    return static_cast<const TreeView *>(tree)->is_expanded(id);
}
size_t tree_view_node_count(const vx_widget *tree) { return static_cast<const TreeView *>(tree)->count(); }
vx_result tree_view_scroll_to(vx_widget *tree, uint32_t id) { return static_cast<TreeView *>(tree)->scroll_to(id); }

} // namespace vexel::ui
