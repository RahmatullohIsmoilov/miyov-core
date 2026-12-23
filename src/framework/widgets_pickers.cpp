// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2), Phase 4 widget pack: DatePicker and ColorPicker.
//
// Both are a field (a COMBO_BOX) with a grid popup, like a dropdown:
//   DatePicker   a month calendar, Monday first. Value: days since
//                1970-01-01 (proleptic Gregorian). Arrows move a day or a
//                week, Page Up/Down a month (Shift: a year), Home/End the
//                week's first and last day, Enter picks, Escape closes.
//   ColorPicker  a palette of named colors. Value: 0xRRGGBB. Arrows move,
//                Home/End the row's ends, Enter picks, Escape closes.
// Closed, Alt+Down, F4, Space or Enter open the popup and Up/Down change
// the value by one day or one palette color.
//
// While open the popup is published as a GRID of GRID_CELLs with their row
// and column ("Tuesday 15 December 2026", "Blue"), and the cell under the
// keyboard cursor is the focused node, so screen readers follow the arrows.

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <new>

namespace miyov::ui {

namespace {

mv_size ceil_size(mv_size s) { return mv_size{std::ceil(s.width), std::ceil(s.height)}; }

// ---- the shared field + grid popup -----------------------------------------------------

class GridPicker : public mv_widget {
  public:
    GridPicker(uint32_t widget_kind, UiWindow *w) : mv_widget(widget_kind, w) {}
    ~GridPicker() override {
        if (open_) {
            window->close_overlay(this);
        }
        drop_cells();
    }

    uint32_t a11y_role() const override { return MV_A11Y_ROLE_COMBO_BOX; }
    bool focusable() const override { return true; }
    bool popup_in_self() const override { return true; }
    bool measures() const override { return true; }
    mv_size measure(mv_size available) override {
        (void)available;
        TextBlock b;
        b.update(text_context(), font(), widest_field_text(), -1.0f);
        return ceil_size(mv_size{std::max(b.size().width + 40.0f + field_icon_width(), 140.0f),
                                 std::max(b.size().height + 10.0f, control_height())});
    }
    void on_theme_changed() override {
        field_.reset();
        header_.reset();
        cell_blocks_.clear();
    }
    void text_changed(bool from_user) override {
        (void)from_user;
        update_a11y(); // the accessible name
    }

    bool open(const mv_point *at) override {
        (void)at;
        if (open_ || !is_enabled_in_tree() || !is_shown_in_tree()) {
            return open_;
        }
        open_ = true;
        cursor_to_value();
        window->hide_tooltip();
        window->open_overlay(this);
        window->damage(inset(popup_rect(), -16.0f, -16.0f));
        build_cells();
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
        hot_ = -1;
        window->close_overlay(this);
        drop_cells();
        update_a11y();
        window->sync_a11y_focus();
        invalidate();
        return true;
    }
    bool is_open() const override { return open_; }
    void activate() override {
        if (open_) {
            close();
        } else {
            open(nullptr);
        }
    }

    mv_widget *hit_test(mv_point p) override {
        if (open_ && contains(popup_rect(), p)) {
            return this;
        }
        if (!shown || !contains(visible, p)) {
            return nullptr;
        }
        return this;
    }

    bool on_key(const mv_event_key &k) override {
        const uint32_t mods = k.modifiers & kModMask;
        if (!open_) {
            if ((mods == 0U && (k.keycode == MV_KEY_SPACE || k.keycode == MV_KEY_ENTER ||
                                k.keycode == MV_KEY_KP_ENTER || k.keycode == MV_KEY_F4)) ||
                (mods == MV_MOD_ALT && k.keycode == MV_KEY_DOWN)) {
                open(nullptr);
                return true;
            }
            if (mods == 0U && (k.keycode == MV_KEY_UP || k.keycode == MV_KEY_DOWN)) {
                step_value(k.keycode == MV_KEY_DOWN ? 1 : -1);
                return true;
            }
            return false;
        }
        if (mods == MV_MOD_ALT && k.keycode == MV_KEY_UP) {
            choose_cursor();
            return true;
        }
        switch (k.keycode) {
        case MV_KEY_ENTER:
        case MV_KEY_KP_ENTER:
        case MV_KEY_SPACE:
            if (mods == 0U) {
                choose_cursor();
                return true;
            }
            return false;
        case MV_KEY_ESCAPE:
        case MV_KEY_F4:
            close();
            return true;
        case MV_KEY_TAB:
            return false; // closes the popup and moves focus
        default:
            break;
        }
        if (grid_key(k.keycode, mods)) {
            cursor_moved();
            return true;
        }
        return false;
    }

    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != MV_MOUSE_LEFT) {
            return false;
        }
        if (open_ && contains(popup_rect(), e.pos)) {
            if (has_pager()) {
                if (contains(prev_rect(), e.pos)) {
                    page(-1);
                    cursor_moved();
                    return false;
                }
                if (contains(next_rect(), e.pos)) {
                    page(1);
                    cursor_moved();
                    return false;
                }
            }
            const long c = cell_at(e.pos);
            if (c >= 0 && cell_enabled(c)) {
                cursor_ = c;
                choose_cursor();
            }
            return false;
        }
        activate();
        return false;
    }
    void on_mouse_move(mv_point p) override {
        const long c = open_ ? cell_at(p) : -1;
        if (c != hot_) {
            hot_ = c;
            if (open_) {
                window->damage(popup_rect());
            }
        }
    }

    void paint(Painter &p) override {
        const Theme &t = theme();
        const float r = t.control_radius;
        const bool on = is_enabled_in_tree();
        if (has_focus() && window->focus_visible) {
            p.focus_ring(frame, r);
        }
        mv_color fill = t.control_bg;
        if (on && (hovered || open_)) {
            fill = t.control_hover;
        }
        p.bordered(frame, r, fill, open_ ? t.accent : t.control_border);
        const mv_color saved = p.bg;
        p.bg = fill;
        float x = frame.x + 10.0f;
        const float iw = field_icon_width();
        if (iw > 0.0f) {
            paint_field_icon(p, mv_rect{x, frame.y + 6.0f, iw - 6.0f, frame.height - 12.0f});
            x += iw;
        }
        field_.update(text_context(), font(), field_text(), -1.0f);
        const mv_size s = field_.size();
        const mv_rect clip = intersect(inset(frame, 8.0f, 0.0f), visible);
        p.text(field_, mv_point{x, frame.y + std::round((frame.height - s.height) * 0.5f)},
               on ? t.text : t.text_disabled, &clip);
        p.icon(Icon::ChevronDown, mv_point{frame.x + frame.width - 16.0f, frame.y + frame.height * 0.5f},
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
        const float r = std::max(t.control_radius, 6.0f);
        p.shadow(pr, r, 6.0f, mv_point{0.0f, 3.0f}, t.shadow);
        p.bordered(pr, r, t.surface, t.surface_border);
        const mv_color saved = p.bg;
        p.bg = t.surface;
        if (has_pager()) {
            header_.update(text_context(), font(1.0f, MV_FONT_WEIGHT_SEMIBOLD), header_text(), -1.0f);
            const mv_size hs = header_.size();
            p.text(header_, mv_point{pr.x + std::round((pr.width - hs.width) * 0.5f), pr.y + std::round((kHeader - hs.height) * 0.5f) + 4.0f},
                   t.text);
            p.icon(Icon::ChevronLeft, center(prev_rect()), t.text_secondary);
            p.icon(Icon::ChevronRight, center(next_rect()), t.text_secondary);
        }
        paint_column_titles(p, pr);
        const long n = cell_count();
        if (static_cast<long>(cell_blocks_.size()) != n) {
            cell_blocks_.clear();
            cell_blocks_.resize(static_cast<size_t>(n));
        }
        for (long i = 0; i < n; ++i) {
            const mv_rect cr = cell_rect(i);
            if (empty(intersect(cr, p.damage))) {
                continue;
            }
            paint_cell(p, i, cr, i == cursor_, i == hot_);
        }
        p.bg = saved;
    }

    void update_a11y() override {
        mv_widget::update_a11y();
        if (a11y == nullptr) {
            return;
        }
        mv_a11y_node_set_value(a11y, value_text().c_str());
        uint32_t st = mv_a11y_node_get_state(a11y);
        if (open_) {
            st |= MV_A11Y_STATE_EXPANDED;
        }
        mv_a11y_node_set_state(a11y, st);
        mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_CLICK);
        mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_EXPAND);
        mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_COLLAPSE);
        mv_a11y_node_add_action(a11y, MV_A11Y_ACTION_SET_VALUE);
        sync_cells();
    }
    mv_a11y_node *a11y_focus_node() override {
        if (open_ && cursor_ >= 0 && static_cast<size_t>(cursor_) < cells_.size()) {
            return cells_[static_cast<size_t>(cursor_)];
        }
        return a11y;
    }
    bool owns_a11y_node(mv_a11y_node_id id) const override {
        if (mv_widget::owns_a11y_node(id) || (grid_ != nullptr && mv_a11y_node_get_id(grid_) == id)) {
            return true;
        }
        return cell_of(id) >= 0;
    }
    bool on_a11y_action(const A11yAction &a) override {
        if (const long c = cell_of(a.target); c >= 0) {
            if (a.action == MV_A11Y_ACTION_CLICK && cell_enabled(c)) {
                cursor_ = c;
                choose_cursor();
                return true;
            }
            if (a.action == MV_A11Y_ACTION_FOCUS) {
                cursor_ = c;
                cursor_moved();
                return true;
            }
            return false;
        }
        switch (a.action) {
        case MV_A11Y_ACTION_EXPAND:
            return open(nullptr);
        case MV_A11Y_ACTION_COLLAPSE:
            return close();
        case MV_A11Y_ACTION_SET_VALUE:
            return is_enabled_in_tree() && parse_value(a.value);
        default:
            return mv_widget::on_a11y_action(a);
        }
    }

  protected:
    static constexpr float kHeader = 36.0f;
    static constexpr float kPad = 8.0f;

    // ---- what a picker provides ----
    virtual std::string field_text() const = 0;
    virtual std::string widest_field_text() const { return field_text(); }
    virtual std::string value_text() const = 0;
    virtual float field_icon_width() const { return 0.0f; }
    virtual void paint_field_icon(Painter &p, const mv_rect &r) { (void)p, (void)r; }
    virtual long columns() const = 0;
    virtual long cell_count() const = 0;
    virtual mv_size cell_size() const = 0;
    virtual bool has_pager() const { return false; }
    virtual std::string header_text() const { return std::string(); }
    virtual void page(int dir) { (void)dir; }
    virtual float column_titles_height() const { return 0.0f; }
    virtual void paint_column_titles(Painter &p, const mv_rect &pr) { (void)p, (void)pr; }
    virtual std::string grid_label() const = 0;
    virtual std::string cell_label(long i) const = 0;
    virtual bool cell_enabled(long i) const {
        (void)i;
        return true;
    }
    virtual void paint_cell(Painter &p, long i, const mv_rect &r, bool cursor, bool hot) = 0;
    // Arrow keys and friends while open; moves cursor_ (true if handled).
    virtual bool grid_key(uint32_t key, uint32_t mods) = 0;
    virtual void cursor_to_value() = 0;
    virtual void choose(long i) = 0;
    virtual void step_value(int dir) = 0;
    virtual bool parse_value(const std::string &s) = 0;

    // ---- helpers for pickers ----
    mv_rect popup_rect() const {
        const mv_size cs = cell_size();
        const long cols = columns();
        const long rows = (cell_count() + cols - 1) / cols;
        const float w = static_cast<float>(cols) * cs.width + 2.0f * kPad;
        const float h = (has_pager() ? kHeader : 0.0f) + column_titles_height() + static_cast<float>(rows) * cs.height +
                        2.0f * kPad;
        const float below = frame.y + frame.height + 4.0f;
        float y = below;
        if (below + h > window->height - 4.0f && frame.y - 4.0f - h >= window->titlebar_height()) {
            y = frame.y - 4.0f - h;
        }
        float x = frame.x;
        x = std::clamp(x, 4.0f, std::max(4.0f, window->width - w - 4.0f));
        return mv_rect{std::round(x), std::round(y), w, h};
    }
    mv_rect cell_rect(long i) const {
        const mv_rect pr = popup_rect();
        const mv_size cs = cell_size();
        const long cols = columns();
        const float top = pr.y + kPad + (has_pager() ? kHeader : 0.0f) + column_titles_height();
        return mv_rect{pr.x + kPad + static_cast<float>(i % cols) * cs.width,
                       top + static_cast<float>(i / cols) * cs.height, cs.width, cs.height};
    }
    mv_rect prev_rect() const {
        const mv_rect pr = popup_rect();
        return mv_rect{pr.x + kPad, pr.y + kPad, 28.0f, kHeader - 8.0f};
    }
    mv_rect next_rect() const {
        const mv_rect pr = popup_rect();
        return mv_rect{pr.x + pr.width - kPad - 28.0f, pr.y + kPad, 28.0f, kHeader - 8.0f};
    }
    static mv_point center(const mv_rect &r) { return mv_point{r.x + r.width * 0.5f, r.y + r.height * 0.5f}; }
    long cell_at(mv_point p) const {
        for (long i = 0; i < cell_count(); ++i) {
            if (contains(cell_rect(i), p)) {
                return i;
            }
        }
        return -1;
    }
    void choose_cursor() {
        const long c = cursor_;
        close();
        if (c >= 0 && cell_enabled(c)) {
            choose(c);
        }
    }
    void cursor_moved() {
        if (!open_) {
            return;
        }
        sync_cells();
        window->damage(popup_rect());
        window->sync_a11y_focus();
    }
    // The value changed: repaint, publish and notify.
    void value_changed() {
        invalidate();
        update_a11y();
        notify_value_binding();
        emit(MV_WIDGET_EVENT_CHANGE);
    }
    // Rebuild cell labels (a calendar's month changed).
    void relabel() {
        cell_blocks_.clear();
        sync_cells();
    }

    long cursor_ = 0;
    long hot_ = -1;
    bool open_ = false;
    std::vector<TextBlock> cell_blocks_;

  private:
    void build_cells() {
        drop_cells();
        if (a11y == nullptr) {
            return;
        }
        if (mv_a11y_node_add_child(a11y, MV_A11Y_ROLE_GRID, &grid_) != MV_OK) {
            grid_ = nullptr;
            return;
        }
        window->register_node(this, grid_);
        const long n = cell_count();
        for (long i = 0; i < n; ++i) {
            mv_a11y_node *c = nullptr;
            if (mv_a11y_node_add_child(grid_, MV_A11Y_ROLE_GRID_CELL, &c) != MV_OK) {
                break;
            }
            mv_a11y_node_add_action(c, MV_A11Y_ACTION_CLICK);
            window->register_node(this, c);
            cells_.push_back(c);
        }
        sync_cells();
    }
    void sync_cells() {
        if (!open_ || grid_ == nullptr) {
            return;
        }
        const long cols = columns();
        const long n = cell_count();
        mv_a11y_node_set_label(grid_, grid_label().c_str());
        mv_a11y_node_set_table_size(grid_, static_cast<uint32_t>((n + cols - 1) / cols), static_cast<uint32_t>(cols));
        const mv_rect pr = popup_rect();
        mv_a11y_node_set_bounds(grid_, &pr);
        for (size_t j = 0; j < cells_.size(); ++j) {
            const auto i = static_cast<long>(j);
            mv_a11y_node *c = cells_[j];
            mv_a11y_node_set_label(c, cell_label(i).c_str());
            mv_a11y_node_set_table_index(c, static_cast<uint32_t>(i / cols), static_cast<uint32_t>(i % cols));
            uint32_t st = MV_A11Y_STATE_FOCUSABLE;
            if (i == cursor_) {
                st |= MV_A11Y_STATE_SELECTED;
            }
            if (!cell_enabled(i)) {
                st |= MV_A11Y_STATE_DISABLED;
            }
            mv_a11y_node_set_state(c, st);
            const mv_rect cr = cell_rect(i);
            mv_a11y_node_set_bounds(c, &cr);
        }
        window->a11y_dirty = true;
    }
    void drop_cells() {
        for (mv_a11y_node *c : cells_) {
            window->unregister_node(c);
        }
        cells_.clear();
        if (grid_ != nullptr) {
            window->unregister_node(grid_);
            mv_a11y_node_remove(grid_);
            grid_ = nullptr;
            window->a11y_dirty = true;
        }
    }
    long cell_of(mv_a11y_node_id id) const {
        for (size_t j = 0; j < cells_.size(); ++j) {
            if (mv_a11y_node_get_id(cells_[j]) == id) {
                return static_cast<long>(j);
            }
        }
        return -1;
    }

    TextBlock field_;
    TextBlock header_;
    mv_a11y_node *grid_ = nullptr;
    std::vector<mv_a11y_node *> cells_;
};

// ---- DatePicker ---------------------------------------------------------------------

const char *const kMonths[12] = {"January", "February", "March",     "April",   "May",      "June",
                                 "July",    "August",   "September", "October", "November", "December"};
const char *const kWeekdays[7] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
const char *const kWeekdayShort[7] = {"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};

// Days since 1970-01-01 of years 1 and 9999's ends: the supported range.
const int64_t kMinDay = days_from_civil(1, 1, 1);
const int64_t kMaxDay = days_from_civil(9999, 12, 31);

// 0 = Monday.
uint32_t weekday(int64_t days) {
    // 1970-01-01 was a Thursday (3).
    return static_cast<uint32_t>(((days % 7) + 7 + 3) % 7);
}

int64_t today() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    return days_from_civil(local.tm_year + 1900, static_cast<uint32_t>(local.tm_mon + 1),
                           static_cast<uint32_t>(local.tm_mday));
}

std::string iso(int64_t days) {
    int32_t y = 0;
    uint32_t m = 0;
    uint32_t d = 0;
    civil_from_days(days, y, m, d);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02u-%02u", static_cast<int>(y), static_cast<unsigned>(m),
                  static_cast<unsigned>(d));
    return buf;
}

std::string long_date(int64_t days) {
    int32_t y = 0;
    uint32_t m = 0;
    uint32_t d = 0;
    civil_from_days(days, y, m, d);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%s %u %s %d", kWeekdays[weekday(days)], static_cast<unsigned>(d), kMonths[m - 1],
                  static_cast<int>(y));
    return buf;
}

class DatePicker final : public GridPicker {
  public:
    explicit DatePicker(UiWindow *w) : GridPicker(MV_WIDGET_DATE_PICKER, w), value_(today()) {}

    bool has_value() const override { return true; }
    double get_value() const override { return static_cast<double>(value_); }
    void set_value(double v, bool from_user) override {
        (void)from_user;
        if (!std::isfinite(v)) {
            return;
        }
        const auto d = static_cast<int64_t>(std::clamp(std::floor(v), static_cast<double>(kMinDay),
                                                        static_cast<double>(kMaxDay)));
        if (d == value_) {
            return;
        }
        value_ = d;
        if (open_) {
            cursor_day_ = d;
            relabel();
            cursor_moved();
        }
        value_changed();
    }

  protected:
    std::string field_text() const override { return iso(value_); }
    std::string widest_field_text() const override { return "0000-00-00"; }
    std::string value_text() const override { return iso(value_); }
    long columns() const override { return 7; }
    long cell_count() const override { return 42; }
    mv_size cell_size() const override { return mv_size{36.0f, 30.0f}; }
    bool has_pager() const override { return true; }
    std::string header_text() const override {
        int32_t y = 0;
        uint32_t m = 0;
        uint32_t d = 0;
        civil_from_days(cursor_day_, y, m, d);
        char buf[48];
        std::snprintf(buf, sizeof(buf), "%s %d", kMonths[m - 1], static_cast<int>(y));
        return buf;
    }
    std::string grid_label() const override { return header_text(); }
    void page(int dir) override { move_months(dir); }
    float column_titles_height() const override { return 24.0f; }
    void paint_column_titles(Painter &p, const mv_rect &pr) override {
        const Theme &t = theme();
        const mv_size cs = cell_size();
        if (titles_.size() != 7) {
            titles_.clear();
            titles_.resize(7);
        }
        const float y = pr.y + kPad + kHeader;
        for (size_t i = 0; i < 7; ++i) {
            titles_[i].update(text_context(), font(0.85f), kWeekdayShort[i], -1.0f);
            const mv_size s = titles_[i].size();
            const float x = pr.x + kPad + static_cast<float>(i) * cs.width;
            p.text(titles_[i], mv_point{x + std::round((cs.width - s.width) * 0.5f), y + std::round((24.0f - s.height) * 0.5f)},
                   t.text_secondary);
        }
    }
    std::string cell_label(long i) const override { return long_date(day_of(i)); }
    bool cell_enabled(long i) const override {
        const int64_t d = day_of(i);
        return d >= kMinDay && d <= kMaxDay;
    }
    void paint_cell(Painter &p, long i, const mv_rect &r, bool cursor, bool hot) override {
        const Theme &t = theme();
        const int64_t d = day_of(i);
        int32_t y = 0;
        uint32_t m = 0;
        uint32_t day = 0;
        civil_from_days(d, y, m, day);
        int32_t cy = 0;
        uint32_t cm = 0;
        uint32_t cd = 0;
        civil_from_days(cursor_day_, cy, cm, cd);
        const bool in_month = m == cm && y == cy;
        const mv_rect box = inset(r, 2.0f, 1.0f);
        mv_color fg = in_month ? t.text : t.text_disabled;
        p.bg = t.surface;
        if (d == value_) {
            p.round(box, t.control_radius, t.accent);
            p.bg = t.accent;
            fg = t.accent_text;
        } else if (cursor || hot) {
            p.round(box, t.control_radius, t.control_hover);
            p.bg = t.control_hover;
        }
        if (cursor) {
            p.outline(box, d == value_ ? t.accent_text : t.accent, window->focus_visible ? 2.0f : 1.0f);
        }
        if (d == today_) {
            p.fill(mv_rect{box.x + box.width * 0.5f - 6.0f, box.y + box.height - 4.0f, 12.0f, 2.0f},
                   d == value_ ? t.accent_text : t.accent);
        }
        char buf[4];
        std::snprintf(buf, sizeof(buf), "%u", static_cast<unsigned>(day));
        TextBlock &b = cell_blocks_[static_cast<size_t>(i)];
        b.update(text_context(), font(0.93f), buf, -1.0f);
        const mv_size s = b.size();
        p.text(b, mv_point{r.x + std::round((r.width - s.width) * 0.5f), r.y + std::round((r.height - s.height) * 0.5f)}, fg);
    }
    bool grid_key(uint32_t key, uint32_t mods) override {
        const bool shift = mods == MV_MOD_SHIFT;
        if (mods != 0U && !shift) {
            return false;
        }
        int64_t d = cursor_day_;
        switch (key) {
        case MV_KEY_LEFT:
            d -= 1;
            break;
        case MV_KEY_RIGHT:
            d += 1;
            break;
        case MV_KEY_UP:
            d -= 7;
            break;
        case MV_KEY_DOWN:
            d += 7;
            break;
        case MV_KEY_HOME:
            d -= weekday(d);
            break;
        case MV_KEY_END:
            d += 6 - weekday(d);
            break;
        case MV_KEY_PAGE_UP:
            move_months(shift ? -12 : -1);
            return true;
        case MV_KEY_PAGE_DOWN:
            move_months(shift ? 12 : 1);
            return true;
        default:
            return false;
        }
        set_cursor_day(d);
        return true;
    }
    void cursor_to_value() override {
        today_ = today();
        set_cursor_day(value_);
    }
    void choose(long i) override { set_value(static_cast<double>(day_of(i)), true); }
    void step_value(int dir) override { set_value(static_cast<double>(value_ + dir), true); }
    bool parse_value(const std::string &s) override {
        // YYYY-MM-DD (1 to 4 digit year, 1 or 2 digit month and day).
        unsigned fields[3] = {0, 0, 0};
        size_t field = 0;
        size_t digits = 0;
        for (const char ch : s) {
            if (ch >= '0' && ch <= '9') {
                if (++digits > (field == 0 ? 4U : 2U)) {
                    return false;
                }
                fields[field] = fields[field] * 10U + static_cast<unsigned>(ch - '0');
            } else if (ch == '-' && digits > 0 && field < 2) {
                ++field;
                digits = 0;
            } else {
                return false;
            }
        }
        const int y = static_cast<int>(fields[0]);
        const unsigned m = fields[1];
        const unsigned d = fields[2];
        if (field != 2 || digits == 0 || y < 1 || !valid_date(y, m, d)) {
            return false;
        }
        set_value(static_cast<double>(days_from_civil(y, m, d)), true);
        return true;
    }

  private:
    // The first cell is the Monday on or before the 1st of the cursor's month.
    int64_t first_cell() const {
        int32_t y = 0;
        uint32_t m = 0;
        uint32_t d = 0;
        civil_from_days(cursor_day_, y, m, d);
        const int64_t first = days_from_civil(y, m, 1);
        return first - weekday(first);
    }
    int64_t day_of(long i) const { return first_cell() + i; }
    void set_cursor_day(int64_t d) {
        d = std::clamp(d, kMinDay, kMaxDay);
        const int64_t before_first = first_cell();
        cursor_day_ = d;
        if (first_cell() != before_first) {
            relabel(); // another month
        }
        cursor_ = static_cast<long>(cursor_day_ - first_cell());
    }
    void move_months(int n) {
        int32_t y = 0;
        uint32_t m = 0;
        uint32_t d = 0;
        civil_from_days(cursor_day_, y, m, d);
        int64_t months = static_cast<int64_t>(y) * 12 + (m - 1) + n;
        y = static_cast<int32_t>(months / 12);
        m = static_cast<uint32_t>(months % 12) + 1;
        if (y < 1 || y > 9999) {
            return;
        }
        d = std::min(d, days_in_month(y, m));
        set_cursor_day(days_from_civil(y, m, d));
    }

    int64_t value_;
    int64_t cursor_day_ = 0;
    int64_t today_ = 0;
    std::vector<TextBlock> titles_;
};

// ---- ColorPicker ------------------------------------------------------------------------

struct NamedColor {
    const char *name;
    uint32_t rgb;
};

constexpr NamedColor kPalette[] = {
    {"Black", 0x000000},       {"Dark gray", 0x444444}, {"Gray", 0x888888},        {"Light gray", 0xCCCCCC},
    {"White", 0xFFFFFF},       {"Brown", 0x8B5A2B},     {"Beige", 0xF5DEB3},       {"Navy", 0x1F2A5C},
    {"Red", 0xE53935},         {"Orange", 0xFB8C00},    {"Yellow", 0xFDD835},      {"Lime", 0xC0CA33},
    {"Green", 0x43A047},       {"Teal", 0x00897B},      {"Cyan", 0x00ACC1},        {"Blue", 0x3366FF},
    {"Indigo", 0x3949AB},      {"Purple", 0x8E24AA},    {"Magenta", 0xD81B60},     {"Pink", 0xF48FB1},
    {"Light red", 0xFFCDD2},   {"Light green", 0xC8E6C9}, {"Light blue", 0xBBDEFB}, {"Lavender", 0xD1C4E9},
};
constexpr long kPaletteSize = static_cast<long>(sizeof(kPalette) / sizeof(kPalette[0]));

std::string hex(uint32_t rgb) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%06X", static_cast<unsigned>(rgb & 0xFFFFFFU));
    return buf;
}

mv_color to_color(uint32_t rgb) {
    return mv_color{static_cast<float>((rgb >> 16U) & 0xFFU) / 255.0f, static_cast<float>((rgb >> 8U) & 0xFFU) / 255.0f,
                    static_cast<float>(rgb & 0xFFU) / 255.0f, 1.0f};
}

uint32_t from_color(mv_color c) {
    const auto ch = [](float v) {
        return static_cast<uint32_t>(std::lround(std::clamp(std::isfinite(v) ? v : 0.0f, 0.0f, 1.0f) * 255.0f));
    };
    return (ch(c.r) << 16U) | (ch(c.g) << 8U) | ch(c.b);
}

long palette_index(uint32_t rgb) {
    for (long i = 0; i < kPaletteSize; ++i) {
        if (kPalette[i].rgb == rgb) {
            return i;
        }
    }
    return -1;
}

class ColorPicker final : public GridPicker {
  public:
    explicit ColorPicker(UiWindow *w) : GridPicker(MV_WIDGET_COLOR_PICKER, w) {}

    bool has_value() const override { return true; }
    double get_value() const override { return static_cast<double>(value_); }
    void set_value(double v, bool from_user) override {
        (void)from_user;
        if (!std::isfinite(v)) {
            return;
        }
        const auto rgb = static_cast<uint32_t>(std::clamp(std::lround(v), 0L, 0xFFFFFFL));
        if (rgb == value_) {
            return;
        }
        value_ = rgb;
        value_changed();
    }

  protected:
    std::string field_text() const override { return hex(value_); }
    std::string widest_field_text() const override { return "#WWWWWW"; }
    std::string value_text() const override {
        const long i = palette_index(value_);
        return i >= 0 ? std::string(kPalette[i].name) + " " + hex(value_) : hex(value_);
    }
    float field_icon_width() const override { return 28.0f; }
    void paint_field_icon(Painter &p, const mv_rect &r) override {
        const mv_rect sw{r.x, r.y, r.width, r.height};
        p.bordered(sw, 3.0f, to_color(value_), theme().control_border);
    }
    long columns() const override { return 8; }
    long cell_count() const override { return kPaletteSize; }
    mv_size cell_size() const override { return mv_size{30.0f, 30.0f}; }
    std::string grid_label() const override { return "Colors"; }
    std::string cell_label(long i) const override { return kPalette[i].name; }
    void paint_cell(Painter &p, long i, const mv_rect &r, bool cursor, bool hot) override {
        const Theme &t = theme();
        const mv_rect sw = inset(r, 4.0f, 4.0f);
        if (cursor || hot) {
            p.round(inset(r, 1.0f, 1.0f), t.control_radius, t.control_hover);
        }
        p.bordered(sw, 3.0f, to_color(kPalette[i].rgb), mix(t.control_border, t.text, 0.2f));
        if (kPalette[i].rgb == value_) {
            const mv_color c = to_color(kPalette[i].rgb);
            const float lum = 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
            p.icon(Icon::Check, center(sw), lum > 0.55f ? mv_color{0.0f, 0.0f, 0.0f, 1.0f} : mv_color{1.0f, 1.0f, 1.0f, 1.0f});
        }
        if (cursor) {
            p.outline(inset(r, 1.0f, 1.0f), t.accent, window->focus_visible ? 2.0f : 1.0f);
        }
    }
    bool grid_key(uint32_t key, uint32_t mods) override {
        if (mods != 0U) {
            return false;
        }
        const long cols = columns();
        long c = cursor_;
        switch (key) {
        case MV_KEY_LEFT:
            c = c > 0 ? c - 1 : c;
            break;
        case MV_KEY_RIGHT:
            c = c + 1 < kPaletteSize ? c + 1 : c;
            break;
        case MV_KEY_UP:
            c = c - cols >= 0 ? c - cols : c;
            break;
        case MV_KEY_DOWN:
            c = c + cols < kPaletteSize ? c + cols : c;
            break;
        case MV_KEY_HOME:
            c -= c % cols;
            break;
        case MV_KEY_END:
            c = std::min(kPaletteSize - 1, c - c % cols + cols - 1);
            break;
        default:
            return false;
        }
        cursor_ = c;
        return true;
    }
    void cursor_to_value() override {
        const long i = palette_index(value_);
        cursor_ = i >= 0 ? i : 0;
    }
    void choose(long i) override { set_value(static_cast<double>(kPalette[i].rgb), true); }
    void step_value(int dir) override {
        long i = palette_index(value_);
        i = i < 0 ? 0 : std::clamp(i + dir, 0L, kPaletteSize - 1);
        set_value(static_cast<double>(kPalette[i].rgb), true);
    }
    bool parse_value(const std::string &s) override {
        std::string h = s;
        while (!h.empty() && h.back() == ' ') {
            h.pop_back();
        }
        // "#RRGGBB" (or a palette name, as screen readers may offer it).
        for (long i = 0; i < kPaletteSize; ++i) {
            if (h == kPalette[i].name) {
                set_value(static_cast<double>(kPalette[i].rgb), true);
                return true;
            }
        }
        const size_t hash = h.rfind('#');
        if (hash == std::string::npos || h.size() - hash != 7) {
            return false;
        }
        char *end = nullptr;
        const unsigned long v = std::strtoul(h.c_str() + hash + 1, &end, 16);
        if (end != h.c_str() + h.size()) {
            return false;
        }
        set_value(static_cast<double>(v), true);
        return true;
    }

  private:
    uint32_t value_ = 0x3366FF;
};

} // namespace

std::unique_ptr<mv_widget> make_date_picker(UiWindow *window) { return std::make_unique<DatePicker>(window); }
std::unique_ptr<mv_widget> make_color_picker(UiWindow *window) { return std::make_unique<ColorPicker>(window); }

mv_result color_picker_set(mv_widget *picker, mv_color color) {
    picker->set_value(static_cast<double>(from_color(color)), false);
    return MV_OK;
}

mv_result color_picker_get(const mv_widget *picker, mv_color *out) {
    *out = to_color(static_cast<uint32_t>(picker->get_value()));
    return MV_OK;
}

// ---- calendar helpers (Howard Hinnant's algorithms) ------------------------------------

int64_t days_from_civil(int32_t year, uint32_t month, uint32_t day) {
    const int64_t y = static_cast<int64_t>(year) - (month <= 2 ? 1 : 0);
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const auto yoe = static_cast<uint32_t>(y - era * 400);
    const uint32_t doy = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
    const uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

void civil_from_days(int64_t days, int32_t &year, uint32_t &month, uint32_t &day) {
    const int64_t z = days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const auto doe = static_cast<uint32_t>(z - era * 146097);
    const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t y = static_cast<int64_t>(yoe) + era * 400;
    const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const uint32_t mp = (5 * doy + 2) / 153;
    day = doy - (153 * mp + 2) / 5 + 1;
    month = mp < 10 ? mp + 3 : mp - 9;
    year = static_cast<int32_t>(y + (month <= 2 ? 1 : 0));
}

uint32_t days_in_month(int32_t year, uint32_t month) {
    static const uint32_t kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) {
        return 0;
    }
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return month == 2 && leap ? 29 : kDays[month - 1];
}

bool valid_date(int32_t year, uint32_t month, uint32_t day) {
    return month >= 1 && month <= 12 && day >= 1 && day <= days_in_month(year, month);
}

} // namespace miyov::ui
