// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2), Phase 4 widget pack: MenuBar and Menu.
//
//   MenuBar  a row of menu titles. It is not in the Tab ring: F10, a tap of
//            Alt or Alt+mnemonic opens its menus, as on every desktop;
//            Left/Right in an open menu move to the neighboring menu.
//   Menu     a popup of items with mnemonics ("&Save"), shortcuts shown at
//            the right (they work from anywhere in the window while the
//            menu is closed), check marks, disabled items and separators.
//            A menu is a MENU_BAR's child or a context menu
//            (mv_widget_set_context_menu) and opens over everything.
//
// While a menu is open its items are published as MENU_ITEM nodes with
// their keyboard shortcut and access key, and the highlighted item is the
// focused node, so screen readers follow the keyboard. Separators are not
// published (they are not items for a screen reader).

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <new>

namespace miyov::ui {

namespace {

constexpr float kSeparatorHeight = 9.0f;

float row_height_for(const mv_widget &w) {
    mv_font_metrics m{};
    if (mv_font *f = w.font()) {
        mv_font_get_metrics(f, &m);
    }
    return std::round(std::max(m.line_height, w.theme().font_size * 1.2f) + 10.0f);
}

// Underline under the mnemonic letter of `block` drawn at `at`.
void draw_mnemonic(Painter &p, const TextBlock &block, size_t byte, mv_point at, mv_color color) {
    if (byte == std::string::npos || block.layout() == nullptr) {
        return;
    }
    mv_rect a{};
    mv_rect b{};
    size_t next = byte;
    if (mv_text_layout_caret_rect(block.layout(), byte, &a) != MV_OK ||
        mv_text_layout_move_caret(block.layout(), byte, MV_CARET_NEXT_CHAR, &next) != MV_OK ||
        mv_text_layout_caret_rect(block.layout(), next, &b) != MV_OK) {
        return;
    }
    const float x0 = std::min(a.x, b.x);
    const float x1 = std::max(a.x, b.x);
    if (x1 - x0 < 1.0f) {
        return;
    }
    const float y = at.y + std::round(block.baseline() + 2.0f);
    p.fill(mv_rect{std::round(at.x + x0), y, std::max(1.0f, std::round(x1 - x0)), 1.0f}, color);
}

struct MenuEntry {
    std::string label;      // without the "&"
    uint32_t mnemonic = 0;  // MV_KEY_* or 0
    size_t underline = std::string::npos;
    uint32_t key = 0;       // shortcut
    uint32_t mods = 0;
    uint32_t flags = 0;
    bool separator = false;
    std::string shortcut;   // "Ctrl+S"
    TextBlock block;
    TextBlock short_block;
    mv_a11y_node *node = nullptr; // while the menu is open

    bool enabled() const { return !separator && (flags & MV_MENU_ITEM_DISABLED) == 0U; }
};

class MenuBar;

// ---- Menu ----------------------------------------------------------------------

class Menu final : public mv_widget {
  public:
    explicit Menu(UiWindow *w) : mv_widget(MV_WIDGET_MENU, w) {
        overlay = true;
        window->key_hooks.push_back(this); // item shortcuts
    }
    ~Menu() override {
        if (open_) {
            window->close_overlay(this);
        }
        drop_nodes();
        if (parent != nullptr && parent->kind == MV_WIDGET_MENU_BAR) {
            parent->items_changed();
        }
    }

    uint32_t a11y_role() const override { return MV_A11Y_ROLE_MENU; }
    bool is_menu() const override { return true; }
    bool has_value() const override { return true; }
    double get_value() const override { return static_cast<double>(chosen_); }
    void set_value(double v, bool from_user) override {
        (void)from_user;
        const long n = std::isfinite(v) ? std::lround(v) : -1;
        chosen_ = n >= 0 && n < static_cast<long>(entries_.size()) ? n : -1;
    }
    void on_theme_changed() override {
        for (MenuEntry &e : entries_) {
            e.block.reset();
            e.short_block.reset();
        }
    }
    void text_changed(bool from_user) override {
        mv_widget::text_changed(from_user);
        if (parent != nullptr && parent->kind == MV_WIDGET_MENU_BAR) {
            parent->items_changed(); // the title in the bar
        }
    }
    // mv_widget_clear_items empties the menu.
    void items_changed() override {
        if (items.size() != entries_.size()) {
            if (open_) {
                close();
            }
            entries_.clear();
            items.clear();
        }
    }

    mv_result add(const std::string &item_text, uint32_t key, uint32_t mods, uint32_t flags, bool separator,
                  uint32_t *out_index) {
        try {
            MenuEntry e;
            e.separator = separator;
            if (!separator) {
                e.label = strip_mnemonic(item_text, &e.mnemonic, &e.underline);
                e.key = key;
                e.mods = mods & kModMask;
                e.flags = flags;
                if ((flags & MV_MENU_ITEM_CHECKED) != 0U) {
                    e.flags |= MV_MENU_ITEM_CHECKABLE;
                }
                if (key != 0U) {
                    e.shortcut = shortcut_text(key, e.mods);
                }
            }
            items.push_back(e.label);
            entries_.push_back(std::move(e));
        } catch (const std::bad_alloc &) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        if (out_index != nullptr) {
            *out_index = static_cast<uint32_t>(entries_.size() - 1);
        }
        if (open_) {
            close(); // reopen to see it: geometry and nodes are built on open
        }
        return MV_OK;
    }
    mv_result set_flag(uint32_t index, uint32_t flag, bool on) {
        if (index >= entries_.size() || entries_[index].separator) {
            return MV_ERROR_INVALID_ARGUMENT;
        }
        MenuEntry &e = entries_[index];
        e.flags = on ? (e.flags | flag) : (e.flags & ~flag);
        if (flag == MV_MENU_ITEM_CHECKED) {
            e.flags |= MV_MENU_ITEM_CHECKABLE;
        }
        if (open_) {
            if (!entries_[static_cast<size_t>(std::max(0L, highlight_))].enabled() && highlight_ >= 0) {
                highlight_ = next_item(highlight_, 1);
            }
            window->damage(frame);
            sync_nodes();
        }
        return MV_OK;
    }
    bool has_flag(uint32_t index, uint32_t flag) const {
        return index < entries_.size() && (entries_[index].flags & flag) != 0U;
    }
    // A menu with an enabled item to show.
    bool any_enabled() const {
        return std::any_of(entries_.begin(), entries_.end(), [](const MenuEntry &e) { return e.enabled(); });
    }

    bool open(const mv_point *at) override {
        if (entries_.empty()) {
            return false;
        }
        if (open_) {
            close();
        }
        if (at != nullptr) {
            anchor_ = *at;
        } else if (window->focus != nullptr) {
            anchor_ = mv_point{window->focus->frame.x + 4.0f, window->focus->frame.y + window->focus->frame.height};
        } else {
            anchor_ = mv_point{window->width * 0.5f, window->height * 0.5f};
        }
        open_ = true;
        chosen_ = -1;
        highlight_ = next_item(-1, 1);
        window->hide_tooltip();
        window->open_overlay(this);
        window->damage(inset(frame, -24.0f, -24.0f));
        build_nodes();
        update_a11y();
        if (parent != nullptr && parent->kind == MV_WIDGET_MENU_BAR) {
            parent->update_a11y();
            parent->invalidate();
        }
        window->sync_a11y_focus();
        return true;
    }
    bool close() override {
        if (!open_) {
            return false;
        }
        window->damage(inset(frame, -24.0f, -24.0f));
        open_ = false;
        window->close_overlay(this);
        drop_nodes();
        update_a11y();
        if (parent != nullptr && parent->kind == MV_WIDGET_MENU_BAR) {
            parent->update_a11y();
            parent->invalidate();
        }
        emit(MV_WIDGET_EVENT_CLOSE);
        return true;
    }
    bool is_open() const override { return open_; }

    void placed_self(mv_point &child_offset) override {
        (void)child_offset;
        const float rh = row_height_for(*this);
        float label_w = 0.0f;
        float short_w = 0.0f;
        float h = 8.0f;
        for (MenuEntry &e : entries_) {
            if (e.separator) {
                h += kSeparatorHeight;
                continue;
            }
            e.block.update(text_context(), font(), e.label, -1.0f);
            label_w = std::max(label_w, std::ceil(e.block.size().width));
            if (!e.shortcut.empty()) {
                e.short_block.update(text_context(), font(), e.shortcut, -1.0f);
                short_w = std::max(short_w, std::ceil(e.short_block.size().width));
            }
            h += rh;
        }
        float w = std::max(180.0f, 32.0f + label_w + (short_w > 0.0f ? short_w + 40.0f : 24.0f));
        w = std::min(w, std::max(80.0f, window->width - 8.0f));
        float x = anchor_.x;
        float y = anchor_.y;
        if (x + w > window->width - 4.0f) {
            x = std::max(4.0f, window->width - 4.0f - w);
        }
        if (y + h > window->height - 4.0f) {
            y = std::max(window->titlebar_height(), y - h - (bar_anchor_height_ > 0.0f ? bar_anchor_height_ : 0.0f));
        }
        const mv_rect f{std::round(x), std::round(y), w, std::min(h, std::max(0.0f, window->height - y))};
        if (!placed || !same_rect(f, frame)) {
            if (placed) {
                window->damage(inset(frame, -24.0f, -24.0f));
            }
            frame = f;
            visible = f;
            placed = true;
            window->damage(inset(frame, -24.0f, -24.0f));
            if (a11y != nullptr) {
                mv_a11y_node_set_bounds(a11y, &frame);
            }
            sync_nodes();
        }
    }

    mv_widget *hit_test(mv_point p) override {
        if (!open_) {
            return nullptr;
        }
        if (contains(frame, p)) {
            return this;
        }
        // The bar stays live while one of its menus is open: clicking or
        // hovering another title switches menus.
        if (parent != nullptr && parent->kind == MV_WIDGET_MENU_BAR && contains(parent->visible, p)) {
            return parent;
        }
        return nullptr;
    }

    bool on_key(const mv_event_key &k) override {
        if (!open_) {
            return false;
        }
        const uint32_t mods = k.modifiers & kModMask;
        if ((mods & ~(MV_MOD_SHIFT | MV_MOD_ALT)) != 0U) {
            return false; // Ctrl shortcuts still work with a menu open
        }
        const long n = static_cast<long>(entries_.size());
        switch (k.keycode) {
        case MV_KEY_UP:
            move_highlight(next_item(highlight_ < 0 ? n : highlight_, -1));
            return true;
        case MV_KEY_DOWN:
            move_highlight(next_item(highlight_, 1));
            return true;
        case MV_KEY_HOME:
        case MV_KEY_PAGE_UP:
            move_highlight(next_item(-1, 1));
            return true;
        case MV_KEY_END:
        case MV_KEY_PAGE_DOWN:
            move_highlight(next_item(n, -1));
            return true;
        case MV_KEY_LEFT:
        case MV_KEY_RIGHT:
            if (parent != nullptr && parent->kind == MV_WIDGET_MENU_BAR) {
                switch_in_bar(k.keycode == MV_KEY_RIGHT ? 1 : -1);
            }
            return true;
        case MV_KEY_ENTER:
        case MV_KEY_KP_ENTER:
        case MV_KEY_SPACE:
            if (highlight_ >= 0) {
                choose(highlight_);
            }
            return true;
        case MV_KEY_ESCAPE:
        case MV_KEY_F10:
        case MV_KEY_LEFT_ALT:
        case MV_KEY_RIGHT_ALT:
            if (k.keycode == MV_KEY_ESCAPE || k.keycode == MV_KEY_F10) {
                close();
            }
            return true; // a tap of Alt closes the menu on release (on_alt_tap)
        case MV_KEY_TAB:
            return false; // closes the menu and moves focus
        default:
            break;
        }
        // Mnemonics: the item whose underlined letter is pressed. Several
        // items with one letter: each press moves to the next of them.
        long first = -1;
        long count = 0;
        for (long i = 0; i < n; ++i) {
            const MenuEntry &e = entries_[static_cast<size_t>(i)];
            if (e.enabled() && e.mnemonic != 0U && e.mnemonic == k.keycode) {
                if (first < 0) {
                    first = i;
                }
                ++count;
            }
        }
        if (count == 1) {
            choose(first);
        } else if (count > 1) {
            for (long j = 1; j <= n; ++j) {
                const long i = (std::max(highlight_, -1L) + j + n) % n;
                const MenuEntry &e = entries_[static_cast<size_t>(i)];
                if (e.enabled() && e.mnemonic == k.keycode) {
                    move_highlight(i);
                    break;
                }
            }
        }
        return true; // menus swallow other keys while open
    }

    // Item shortcuts, from anywhere in the window.
    bool on_window_key(const mv_event_key &k) override {
        if (parent == nullptr || !parent->is_shown_in_tree() || !parent->is_enabled_in_tree()) {
            return false;
        }
        const uint32_t mods = k.modifiers & kModMask;
        for (size_t i = 0; i < entries_.size(); ++i) {
            const MenuEntry &e = entries_[i];
            if (e.key != 0U && e.key == k.keycode && e.mods == mods) {
                if (e.enabled()) {
                    if (open_) {
                        close();
                    }
                    trigger(static_cast<long>(i));
                }
                return true; // a disabled item's shortcut does nothing, quietly
            }
        }
        return false;
    }

    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != MV_MOUSE_LEFT && e.button != MV_MOUSE_RIGHT) {
            return false;
        }
        const long row = row_at(e.pos);
        if (row >= 0 && entries_[static_cast<size_t>(row)].enabled()) {
            choose(row);
        }
        return false;
    }
    void on_mouse_move(mv_point p) override {
        const long row = row_at(p);
        if (row >= 0 && row != highlight_ && entries_[static_cast<size_t>(row)].enabled()) {
            move_highlight(row);
        }
    }

    void paint(Painter &p) override { (void)p; }
    void paint_overlay(Painter &p) override {
        if (!open_ || empty(intersect(inset(frame, -24.0f, -24.0f), p.damage))) {
            return;
        }
        const Theme &t = theme();
        const float r = t.control_radius;
        p.shadow(frame, r, 8.0f, mv_point{0.0f, 4.0f}, t.shadow);
        p.bordered(frame, r, t.surface, t.surface_border);
        p.push_clip(inset(frame, 1.0f, 1.0f));
        const mv_color saved = p.bg;
        const float rh = row_height_for(*this);
        float y = frame.y + 4.0f;
        for (size_t i = 0; i < entries_.size(); ++i) {
            MenuEntry &e = entries_[i];
            if (e.separator) {
                p.fill(mv_rect{frame.x + 8.0f, y + std::floor(kSeparatorHeight * 0.5f), frame.width - 16.0f, 1.0f},
                       t.surface_border);
                y += kSeparatorHeight;
                continue;
            }
            const mv_rect row{frame.x + 4.0f, y, frame.width - 8.0f, rh};
            y += rh;
            if (empty(intersect(row, p.damage))) {
                continue;
            }
            const bool hl = static_cast<long>(i) == highlight_;
            mv_color fg = e.enabled() ? t.text : t.text_disabled;
            mv_color fg2 = e.enabled() ? t.text_secondary : t.text_disabled;
            p.bg = t.surface;
            if (hl) {
                p.round(row, r, t.selection);
                p.bg = t.selection;
                fg = t.selection_text;
                fg2 = t.selection_text;
            }
            if ((e.flags & MV_MENU_ITEM_CHECKED) != 0U) {
                p.icon(Icon::Check, mv_point{row.x + 13.0f, row.y + rh * 0.5f}, hl ? t.selection_text : t.accent);
            }
            e.block.update(text_context(), font(), e.label, -1.0f);
            const mv_size s = e.block.size();
            const mv_point at{row.x + 28.0f, row.y + std::round((rh - s.height) * 0.5f)};
            const mv_rect clip = inset(row, 6.0f, 0.0f);
            p.text(e.block, at, fg, &clip);
            if (window->show_access_keys()) {
                draw_mnemonic(p, e.block, e.underline, at, fg);
            }
            if (!e.shortcut.empty()) {
                e.short_block.update(text_context(), font(), e.shortcut, -1.0f);
                const mv_size ss = e.short_block.size();
                p.text(e.short_block,
                       mv_point{row.x + row.width - 12.0f - std::ceil(ss.width),
                                row.y + std::round((rh - ss.height) * 0.5f)},
                       fg2, &clip);
            }
        }
        p.bg = saved;
        p.pop_clip();
    }

    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y == nullptr) {
            return;
        }
        // The bar's title names its menu ("File").
        if (!has_label_override) {
            uint32_t key = 0;
            size_t u = 0;
            mv_a11y_node_set_label(a11y, strip_mnemonic(text, &key, &u).c_str());
        }
        if (open_) {
            mv_a11y_node_set_state(a11y, mv_a11y_node_get_state(a11y) | MV_A11Y_STATE_EXPANDED);
        }
        sync_nodes();
    }
    mv_a11y_node *a11y_focus_node() override {
        if (open_ && highlight_ >= 0 && entries_[static_cast<size_t>(highlight_)].node != nullptr) {
            return entries_[static_cast<size_t>(highlight_)].node;
        }
        return a11y;
    }
    bool owns_a11y_node(mv_a11y_node_id id) const override {
        return mv_widget::owns_a11y_node(id) || index_of(id) >= 0;
    }
    bool on_a11y_action(const A11yAction &a) override {
        const long i = index_of(a.target);
        if (i >= 0) {
            if (a.action == MV_A11Y_ACTION_CLICK && entries_[static_cast<size_t>(i)].enabled()) {
                choose(i);
                return true;
            }
            if (a.action == MV_A11Y_ACTION_FOCUS) {
                move_highlight(i);
                return true;
            }
            return false;
        }
        if (a.action == MV_A11Y_ACTION_EXPAND || a.action == MV_A11Y_ACTION_CLICK) {
            return open(nullptr);
        }
        if (a.action == MV_A11Y_ACTION_COLLAPSE) {
            return close();
        }
        return mv_widget::on_a11y_action(a);
    }

    // Set by the bar before it opens this menu: the title's height, to
    // flip above the bar's title when there is no room below.
    float bar_anchor_height_ = 0.0f;

  private:
    long next_item(long from, int dir) const {
        const long n = static_cast<long>(entries_.size());
        if (n == 0) {
            return -1;
        }
        for (long j = 1; j <= n; ++j) {
            long i = from + dir * j;
            i = ((i % n) + n) % n;
            if (entries_[static_cast<size_t>(i)].enabled()) {
                return i;
            }
        }
        return -1;
    }
    long row_at(mv_point p) const {
        if (!open_ || !contains(inset(frame, 4.0f, 4.0f), p)) {
            return -1;
        }
        const float rh = row_height_for(*this);
        float y = frame.y + 4.0f;
        for (size_t i = 0; i < entries_.size(); ++i) {
            const float h = entries_[i].separator ? kSeparatorHeight : rh;
            if (p.y >= y && p.y < y + h) {
                return entries_[i].separator ? -1 : static_cast<long>(i);
            }
            y += h;
        }
        return -1;
    }
    mv_rect row_rect(size_t index) const {
        const float rh = row_height_for(*this);
        float y = frame.y + 4.0f;
        for (size_t i = 0; i < index && i < entries_.size(); ++i) {
            y += entries_[i].separator ? kSeparatorHeight : rh;
        }
        return mv_rect{frame.x + 4.0f, y, frame.width - 8.0f, entries_[index].separator ? kSeparatorHeight : rh};
    }
    void move_highlight(long i) {
        if (i < 0 || i == highlight_) {
            return;
        }
        highlight_ = i;
        sync_nodes();
        window->damage(frame);
        window->sync_a11y_focus();
    }
    void trigger(long i) {
        MenuEntry &e = entries_[static_cast<size_t>(i)];
        if ((e.flags & MV_MENU_ITEM_CHECKABLE) != 0U) {
            e.flags ^= MV_MENU_ITEM_CHECKED;
        }
        chosen_ = i;
        emit(MV_WIDGET_EVENT_ACTIVATE);
    }
    void choose(long i) {
        close();
        trigger(i);
    }
    void switch_in_bar(int dir);

    void build_nodes() {
        drop_nodes();
        if (a11y == nullptr) {
            return;
        }
        for (MenuEntry &e : entries_) {
            if (e.separator) {
                continue;
            }
            mv_a11y_node *n = nullptr;
            const uint32_t item_role = (e.flags & MV_MENU_ITEM_CHECKABLE) != 0U ? MV_A11Y_ROLE_MENU_ITEM_CHECKBOX
                                                                                : MV_A11Y_ROLE_MENU_ITEM;
            if (mv_a11y_node_add_child(a11y, item_role, &n) != MV_OK) {
                break;
            }
            e.node = n;
            mv_a11y_node_set_label(n, e.label.c_str());
            mv_a11y_node_add_action(n, MV_A11Y_ACTION_CLICK);
            if (!e.shortcut.empty()) {
                mv_a11y_node_set_keyboard_shortcut(n, e.shortcut.c_str());
            }
            if (e.underline != std::string::npos) {
                size_t len = 1;
                const auto c = static_cast<unsigned char>(e.label[e.underline]);
                len = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
                mv_a11y_node_set_access_key(n, e.label.substr(e.underline, len).c_str());
            }
            window->register_node(this, n);
        }
        sync_nodes();
    }
    void sync_nodes() {
        if (!open_) {
            return;
        }
        uint32_t total = 0;
        for (const MenuEntry &e : entries_) {
            total += e.node != nullptr ? 1U : 0U;
        }
        uint32_t pos = 0;
        for (size_t i = 0; i < entries_.size(); ++i) {
            MenuEntry &e = entries_[i];
            if (e.node == nullptr) {
                continue;
            }
            uint32_t st = MV_A11Y_STATE_FOCUSABLE;
            if (!e.enabled()) {
                st |= MV_A11Y_STATE_DISABLED;
            }
            if ((e.flags & MV_MENU_ITEM_CHECKED) != 0U) {
                st |= MV_A11Y_STATE_CHECKED;
            }
            if (static_cast<long>(i) == highlight_) {
                st |= MV_A11Y_STATE_SELECTED;
            }
            mv_a11y_node_set_state(e.node, st);
            mv_a11y_node_set_position_in_set(e.node, ++pos, total);
            if (placed) {
                const mv_rect b = row_rect(i);
                mv_a11y_node_set_bounds(e.node, &b);
            }
        }
        window->a11y_dirty = true;
    }
    void drop_nodes() {
        for (MenuEntry &e : entries_) {
            if (e.node != nullptr) {
                window->unregister_node(e.node);
                mv_a11y_node_remove(e.node);
                e.node = nullptr;
                window->a11y_dirty = true;
            }
        }
    }
    long index_of(mv_a11y_node_id id) const {
        for (size_t i = 0; i < entries_.size(); ++i) {
            if (entries_[i].node != nullptr && mv_a11y_node_get_id(entries_[i].node) == id) {
                return static_cast<long>(i);
            }
        }
        return -1;
    }

    std::vector<MenuEntry> entries_;
    mv_point anchor_{0.0f, 0.0f};
    long highlight_ = -1;
    long chosen_ = -1;
    bool open_ = false;
};

// ---- MenuBar --------------------------------------------------------------------

class MenuBar final : public mv_widget {
  public:
    explicit MenuBar(UiWindow *w) : mv_widget(MV_WIDGET_MENU_BAR, w) {
        window->key_hooks.push_back(this); // F10, Alt, Alt+mnemonic
    }
    ~MenuBar() override {
        while (!children.empty()) {
            children.pop_back(); // menus first: they call items_changed()
        }
        drop_nodes();
    }

    uint32_t a11y_role() const override { return MV_A11Y_ROLE_MENU_BAR; }
    bool measures() const override { return true; }
    void default_style(mv_layout_style &st) override {
        st.width = mv_dimension{100.0f, MV_UNIT_PERCENT};
        st.align_self = MV_ALIGN_STRETCH;
    }
    mv_size measure(mv_size available) override {
        (void)available;
        float w = 0.0f;
        for (const Title &t : titles()) {
            w += t.width;
        }
        return mv_size{w, std::round(control_height() * 0.9f)};
    }
    void on_theme_changed() override { blocks_.clear(); }
    void items_changed() override {
        blocks_.clear();
        relayout();
        sync_nodes();
    }

    mv_result add_menu(const char *title, mv_widget **out_menu) {
        std::unique_ptr<mv_widget> m;
        try {
            m = make_menu(window);
            m->text = title;
        } catch (const std::bad_alloc &) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        mv_widget *raw = nullptr;
        if (const mv_result r = attach_widget(this, std::move(m), &raw); r != MV_OK) {
            return r;
        }
        items_changed();
        if (out_menu != nullptr) {
            *out_menu = raw;
        }
        return MV_OK;
    }

    // Opens menu `index` below its title.
    void open_menu(long index) {
        const std::vector<Menu *> ms = menus();
        if (index < 0 || index >= static_cast<long>(ms.size()) || !is_enabled_in_tree() || !is_shown_in_tree()) {
            return;
        }
        for (Menu *m : ms) {
            if (m->is_open()) {
                m->close();
            }
        }
        const std::vector<Title> ts = titles();
        const mv_rect &r = ts[static_cast<size_t>(index)].rect;
        ms[static_cast<size_t>(index)]->bar_anchor_height_ = frame.height;
        const mv_point at{r.x, frame.y + frame.height};
        ms[static_cast<size_t>(index)]->open(&at);
    }
    long open_index() const {
        const std::vector<Menu *> ms = menus();
        for (size_t i = 0; i < ms.size(); ++i) {
            if (ms[i]->is_open()) {
                return static_cast<long>(i);
            }
        }
        return -1;
    }
    void switch_from(const Menu *from, int dir) {
        const std::vector<Menu *> ms = menus();
        const auto n = static_cast<long>(ms.size());
        long i = static_cast<long>(std::find(ms.begin(), ms.end(), from) - ms.begin());
        for (long j = 0; j < n; ++j) {
            i = ((i + dir) % n + n) % n;
            if (!ms[static_cast<size_t>(i)]->text.empty()) {
                break;
            }
        }
        open_menu(i);
    }

    bool on_window_key(const mv_event_key &k) override {
        if (!is_shown_in_tree() || menus().empty()) {
            return false;
        }
        const uint32_t mods = k.modifiers & kModMask;
        if (k.keycode == MV_KEY_F10 && mods == 0U) {
            if (open_index() >= 0) {
                menus()[static_cast<size_t>(open_index())]->close();
            } else {
                open_menu(0);
            }
            return true;
        }
        if (mods == MV_MOD_ALT) {
            const std::vector<Title> ts = titles();
            for (size_t i = 0; i < ts.size(); ++i) {
                if (ts[i].mnemonic != 0U && ts[i].mnemonic == k.keycode) {
                    open_menu(static_cast<long>(i));
                    return true;
                }
            }
        }
        return false;
    }
    bool on_alt_tap() override {
        if (!is_shown_in_tree() || menus().empty()) {
            return false;
        }
        if (const long i = open_index(); i >= 0) {
            menus()[static_cast<size_t>(i)]->close();
        } else {
            open_menu(0);
        }
        return true;
    }

    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != MV_MOUSE_LEFT) {
            return false;
        }
        const long i = title_at(e.pos);
        if (i < 0) {
            return false;
        }
        if (i == open_index()) {
            menus()[static_cast<size_t>(i)]->close();
        } else {
            open_menu(i);
        }
        return false;
    }
    void on_mouse_move(mv_point p) override {
        const long i = title_at(p);
        if (i != hot_) {
            hot_ = i;
            invalidate();
        }
        const long open = open_index();
        if (open >= 0 && i >= 0 && i != open) {
            open_menu(i); // sliding along the bar switches menus
        }
    }
    void on_hover(bool inside) override {
        hovered = inside;
        if (!inside && hot_ >= 0) {
            hot_ = -1;
            invalidate();
        }
    }

    void paint(Painter &p) override {
        const Theme &t = theme();
        const std::vector<Title> ts = titles();
        const long open = open_index();
        const mv_color saved = p.bg;
        for (size_t i = 0; i < ts.size(); ++i) {
            const Title &tt = ts[i];
            const bool is_open = static_cast<long>(i) == open;
            const bool hot = static_cast<long>(i) == hot_ && is_enabled_in_tree();
            mv_color fg = is_enabled_in_tree() ? t.text : t.text_disabled;
            p.bg = saved;
            const mv_rect r = inset(tt.rect, 1.0f, 3.0f);
            if (is_open) {
                p.round(r, t.control_radius, t.selection);
                p.bg = t.selection;
                fg = t.selection_text;
            } else if (hot) {
                p.round(r, t.control_radius, t.control_hover);
                p.bg = t.control_hover;
            }
            TextBlock &b = blocks_[i];
            const mv_size s = b.size();
            const mv_point at{tt.rect.x + std::round((tt.rect.width - s.width) * 0.5f),
                              tt.rect.y + std::round((tt.rect.height - s.height) * 0.5f)};
            const mv_rect clip = intersect(tt.rect, visible);
            p.text(b, at, fg, &clip);
            if (window->show_access_keys()) {
                draw_mnemonic(p, b, tt.underline, at, fg);
            }
        }
        p.bg = saved;
    }

    void placed_self(mv_point &offset) override {
        (void)offset;
        update_bounds();
    }

    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y != nullptr && a11y_label().empty()) {
            mv_a11y_node_set_label(a11y, "Menu bar");
        }
        sync_nodes();
    }
    bool owns_a11y_node(mv_a11y_node_id id) const override {
        if (mv_widget::owns_a11y_node(id)) {
            return true;
        }
        return std::any_of(nodes_.begin(), nodes_.end(),
                           [id](mv_a11y_node *n) { return mv_a11y_node_get_id(n) == id; });
    }
    bool on_a11y_action(const A11yAction &a) override {
        for (size_t i = 0; i < nodes_.size(); ++i) {
            if (mv_a11y_node_get_id(nodes_[i]) != a.target) {
                continue;
            }
            if (a.action == MV_A11Y_ACTION_CLICK || a.action == MV_A11Y_ACTION_EXPAND ||
                a.action == MV_A11Y_ACTION_FOCUS) {
                if (static_cast<long>(i) != open_index()) {
                    open_menu(static_cast<long>(i));
                }
                return true;
            }
            if (a.action == MV_A11Y_ACTION_COLLAPSE) {
                if (static_cast<long>(i) == open_index()) {
                    menus()[i]->close();
                }
                return true;
            }
            return false;
        }
        return mv_widget::on_a11y_action(a);
    }

  private:
    struct Title {
        mv_rect rect{};
        float width = 0.0f;
        uint32_t mnemonic = 0;
        size_t underline = std::string::npos;
        std::string label;
    };

    std::vector<Menu *> menus() const {
        std::vector<Menu *> out;
        for (const auto &c : children) {
            if (c->kind == MV_WIDGET_MENU) {
                out.push_back(static_cast<Menu *>(c.get()));
            }
        }
        return out;
    }
    std::vector<Title> titles() {
        const std::vector<Menu *> ms = menus();
        std::vector<Title> out(ms.size());
        if (blocks_.size() != ms.size()) {
            blocks_.clear();
            blocks_.resize(ms.size());
        }
        float x = frame.x + 2.0f;
        for (size_t i = 0; i < ms.size(); ++i) {
            Title &t = out[i];
            t.label = strip_mnemonic(ms[i]->text, &t.mnemonic, &t.underline);
            blocks_[i].update(text_context(), font(), t.label, -1.0f);
            t.width = std::ceil(blocks_[i].size().width) + 20.0f;
            t.rect = mv_rect{x, frame.y, t.width, frame.height};
            x += t.width;
        }
        return out;
    }
    long title_at(mv_point p) {
        const std::vector<Title> ts = titles();
        for (size_t i = 0; i < ts.size(); ++i) {
            if (contains(ts[i].rect, p)) {
                return static_cast<long>(i);
            }
        }
        return -1;
    }
    // One MENU_ITEM node per title (expandable; expanded while its menu is
    // open), so screen readers can list and open the menus.
    void sync_nodes() {
        if (a11y == nullptr) {
            return;
        }
        const std::vector<Title> ts = titles();
        while (nodes_.size() > ts.size()) {
            window->unregister_node(nodes_.back());
            mv_a11y_node_remove(nodes_.back());
            nodes_.pop_back();
        }
        while (nodes_.size() < ts.size()) {
            mv_a11y_node *n = nullptr;
            if (mv_a11y_node_add_child(a11y, MV_A11Y_ROLE_MENU_ITEM, &n) != MV_OK) {
                break;
            }
            mv_a11y_node_add_action(n, MV_A11Y_ACTION_CLICK);
            mv_a11y_node_add_action(n, MV_A11Y_ACTION_EXPAND);
            mv_a11y_node_add_action(n, MV_A11Y_ACTION_COLLAPSE);
            nodes_.push_back(n);
            window->register_node(this, n);
        }
        const long open = open_index();
        for (size_t i = 0; i < nodes_.size(); ++i) {
            mv_a11y_node *n = nodes_[i];
            mv_a11y_node_set_label(n, ts[i].label.c_str());
            uint32_t st = MV_A11Y_STATE_EXPANDABLE;
            if (static_cast<long>(i) == open) {
                st |= MV_A11Y_STATE_EXPANDED;
            }
            if (!is_enabled_in_tree()) {
                st |= MV_A11Y_STATE_DISABLED;
            }
            if (!is_shown_in_tree()) {
                st |= MV_A11Y_STATE_HIDDEN;
            }
            mv_a11y_node_set_state(n, st);
            mv_a11y_node_set_position_in_set(n, static_cast<uint32_t>(i + 1), static_cast<uint32_t>(nodes_.size()));
            if (ts[i].underline != std::string::npos) {
                // A menu title's access key includes Alt, as Windows and
                // GTK publish it ("Alt+F"); items inside an open menu use
                // the bare letter.
                const auto c = static_cast<unsigned char>(ts[i].label[ts[i].underline]);
                const size_t len = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
                const std::string key = "Alt+" + ts[i].label.substr(ts[i].underline, len);
                mv_a11y_node_set_access_key(n, key.c_str());
            }
        }
        update_bounds();
        window->a11y_dirty = true;
    }
    void update_bounds() {
        if (!placed) {
            return;
        }
        const std::vector<Title> ts = titles();
        for (size_t i = 0; i < nodes_.size() && i < ts.size(); ++i) {
            mv_a11y_node_set_bounds(nodes_[i], &ts[i].rect);
        }
    }
    void drop_nodes() {
        for (mv_a11y_node *n : nodes_) {
            window->unregister_node(n);
            mv_a11y_node_remove(n);
        }
        nodes_.clear();
    }

    std::vector<TextBlock> blocks_;
    std::vector<mv_a11y_node *> nodes_;
    long hot_ = -1;
};

void Menu::switch_in_bar(int dir) { static_cast<MenuBar *>(parent)->switch_from(this, dir); }

const char *key_name(uint32_t key, char *buf) {
    if (key >= MV_KEY_A && key <= MV_KEY_Z) {
        buf[0] = static_cast<char>('A' + (key - MV_KEY_A));
        buf[1] = '\0';
        return buf;
    }
    if (key >= MV_KEY_1 && key <= MV_KEY_9) {
        buf[0] = static_cast<char>('1' + (key - MV_KEY_1));
        buf[1] = '\0';
        return buf;
    }
    if (key >= MV_KEY_F1 && key <= MV_KEY_F12) {
        std::snprintf(buf, 8, "F%u", static_cast<unsigned>(key - MV_KEY_F1 + 1));
        return buf;
    }
    if (key >= MV_KEY_KP_1 && key <= MV_KEY_KP_9) {
        std::snprintf(buf, 8, "Num %u", static_cast<unsigned>(key - MV_KEY_KP_1 + 1));
        return buf;
    }
    switch (key) {
    case MV_KEY_0: return "0";
    case MV_KEY_ENTER: return "Enter";
    case MV_KEY_ESCAPE: return "Esc";
    case MV_KEY_BACKSPACE: return "Backspace";
    case MV_KEY_TAB: return "Tab";
    case MV_KEY_SPACE: return "Space";
    case MV_KEY_MINUS: return "-";
    case MV_KEY_EQUAL: return "=";
    case MV_KEY_LEFT_BRACKET: return "[";
    case MV_KEY_RIGHT_BRACKET: return "]";
    case MV_KEY_BACKSLASH: return "\\";
    case MV_KEY_SEMICOLON: return ";";
    case MV_KEY_APOSTROPHE: return "'";
    case MV_KEY_GRAVE: return "`";
    case MV_KEY_COMMA: return ",";
    case MV_KEY_PERIOD: return ".";
    case MV_KEY_SLASH: return "/";
    case MV_KEY_INSERT: return "Ins";
    case MV_KEY_DELETE: return "Del";
    case MV_KEY_HOME: return "Home";
    case MV_KEY_END: return "End";
    case MV_KEY_PAGE_UP: return "PgUp";
    case MV_KEY_PAGE_DOWN: return "PgDn";
    case MV_KEY_LEFT: return "Left";
    case MV_KEY_RIGHT: return "Right";
    case MV_KEY_UP: return "Up";
    case MV_KEY_DOWN: return "Down";
    case MV_KEY_KP_0: return "Num 0";
    case MV_KEY_KP_ADD: return "Num +";
    case MV_KEY_KP_SUBTRACT: return "Num -";
    case MV_KEY_KP_MULTIPLY: return "Num *";
    case MV_KEY_KP_DIVIDE: return "Num /";
    case MV_KEY_KP_ENTER: return "Num Enter";
    case MV_KEY_KP_DECIMAL: return "Num .";
    default: return "?";
    }
}

} // namespace

std::unique_ptr<mv_widget> make_menu_bar(UiWindow *window) { return std::make_unique<MenuBar>(window); }
std::unique_ptr<mv_widget> make_menu(UiWindow *window) { return std::make_unique<Menu>(window); }

mv_result menu_bar_add_menu(mv_widget *bar, const char *title, mv_widget **out_menu) {
    return static_cast<MenuBar *>(bar)->add_menu(title, out_menu);
}

mv_result menu_add_item(mv_widget *menu, const char *text, uint32_t key, uint32_t mods, uint32_t flags,
                        bool separator, uint32_t *out_index) {
    return static_cast<Menu *>(menu)->add(text, key, mods, flags, separator, out_index);
}

mv_result menu_set_item_flag(mv_widget *menu, uint32_t index, uint32_t flag, bool on) {
    return static_cast<Menu *>(menu)->set_flag(index, flag, on);
}

bool menu_item_has_flag(const mv_widget *menu, uint32_t index, uint32_t flag) {
    return static_cast<const Menu *>(menu)->has_flag(index, flag);
}

std::string shortcut_text(uint32_t key, uint32_t modifiers) {
    std::string out;
    if ((modifiers & MV_MOD_CTRL) != 0U) {
        out += "Ctrl+";
    }
    if ((modifiers & MV_MOD_ALT) != 0U) {
        out += "Alt+";
    }
    if ((modifiers & MV_MOD_SHIFT) != 0U) {
        out += "Shift+";
    }
    if ((modifiers & MV_MOD_SUPER) != 0U) {
        out += "Super+";
    }
    char buf[16];
    out += key_name(key, buf);
    return out;
}

std::string strip_mnemonic(const std::string &text, uint32_t *out_key, size_t *out_underline_byte) {
    std::string out;
    out.reserve(text.size());
    uint32_t key = 0;
    size_t underline = std::string::npos;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '&') {
            out += text[i];
            continue;
        }
        if (i + 1 < text.size() && text[i + 1] == '&') {
            out += '&'; // "&&": a literal ampersand
            ++i;
            continue;
        }
        if (i + 1 >= text.size() || underline != std::string::npos) {
            continue; // a trailing "&" or a second mnemonic: dropped
        }
        const char c = text[i + 1];
        underline = out.size();
        if (c >= 'a' && c <= 'z') {
            key = MV_KEY_A + static_cast<uint32_t>(c - 'a');
        } else if (c >= 'A' && c <= 'Z') {
            key = MV_KEY_A + static_cast<uint32_t>(c - 'A');
        } else if (c >= '1' && c <= '9') {
            key = MV_KEY_1 + static_cast<uint32_t>(c - '1');
        } else if (c == '0') {
            key = MV_KEY_0;
        }
    }
    if (out_key != nullptr) {
        *out_key = key;
    }
    if (out_underline_byte != nullptr) {
        *out_underline_byte = underline;
    }
    return out;
}

} // namespace miyov::ui
