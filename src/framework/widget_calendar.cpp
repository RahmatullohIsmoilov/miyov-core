// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-ui (Layer 2), Phase 6: Calendar, an in-flow month view.
//
// A GROUP named by the month ("December 2026") holding a GRID of 6 x 7
// GRID_CELLs whose names are full dates in the app's locale ("Monday,
// December 21, 2026"), plus previous / next month BUTTONs. The keyboard
// focus is on the grid's cursor cell, so screen readers read each date as
// the arrows move; the selected date is the SELECTED cell. Month and
// weekday names and the first day of the week come from the app's locale
// (vx_app_set_locale), and change with it.

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <new>

namespace vexel::ui {

namespace {

constexpr long kCells = 42;
constexpr float kCellW = 36.0f;
constexpr float kCellH = 30.0f;
constexpr float kHeader = 36.0f;
constexpr float kTitles = 24.0f;
constexpr float kPad = 8.0f;

const int64_t kMinDay = days_from_civil(1, 1, 1);
const int64_t kMaxDay = days_from_civil(9999, 12, 31);

// 0 = Monday.
uint32_t weekday_of(int64_t days) { return static_cast<uint32_t>(((days % 7) + 7 + 3) % 7); }

int64_t today_days() {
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

class Calendar final : public vx_widget {
  public:
    explicit Calendar(UiWindow *w) : vx_widget(VX_WIDGET_CALENDAR, w), value_(today_days()) {
        cursor_ = value_;
        today_ = value_;
    }
    ~Calendar() override { drop_nodes(); }
    uint32_t a11y_role() const override { return VX_A11Y_ROLE_GROUP; }
    bool focusable() const override { return true; }
    bool measures() const override { return true; }
    vx_size measure(vx_size available) override {
        (void)available;
        return vx_size{7.0f * kCellW + 2.0f * kPad, kHeader + kTitles + 6.0f * kCellH + 2.0f * kPad};
    }
    void attached() override { build_nodes(); }
    void on_theme_changed() override {
        header_.reset();
        cells_text_.clear();
        titles_.clear();
    }
    void locale_changed() override {
        titles_.clear();
        header_.reset();
        cells_text_.clear(); // the first weekday may differ
        update_a11y();
        invalidate();
        if (has_focus()) {
            window->sync_a11y_focus(); // the focused day's cell moved
        }
    }

    bool has_value() const override { return true; }
    double get_value() const override { return static_cast<double>(value_); }
    void set_value(double v, bool from_user) override {
        if (!std::isfinite(v)) {
            return;
        }
        const auto d = static_cast<int64_t>(std::clamp(std::floor(v), static_cast<double>(min_), static_cast<double>(max_)));
        if (d == value_) {
            return;
        }
        const int64_t before = first_cell();
        value_ = d;
        cursor_ = d;
        if (first_cell() != before) {
            cells_text_.clear();
            header_.reset();
        }
        update_a11y(); // the month title and every cell
        invalidate();
        notify_value_binding();
        emit(VX_WIDGET_ON_CHANGE);
        if (has_focus()) {
            window->sync_a11y_focus();
        }
        (void)from_user;
    }
    void set_range(double min, double max, double step) override {
        (void)step;
        min_ = std::isfinite(min) ? std::max(kMinDay, static_cast<int64_t>(std::ceil(min))) : kMinDay;
        max_ = std::isfinite(max) ? std::min(kMaxDay, static_cast<int64_t>(std::floor(max))) : kMaxDay;
        if (max_ < min_) {
            max_ = min_;
        }
        cursor_ = std::clamp(cursor_, min_, max_);
        set_value(static_cast<double>(std::clamp(value_, min_, max_)), false);
        sync_nodes();
        invalidate();
    }
    void activate() override { choose(cursor_, true); }

    bool on_key(const vx_event_key &k) override {
        const uint32_t mods = k.modifiers & kModMask;
        const bool shift = mods == VX_MOD_SHIFT;
        if (mods != 0U && !shift) {
            return false;
        }
        int64_t d = cursor_;
        const uint32_t first = first_weekday();
        const uint32_t col = (weekday_of(d) + 7U - first) % 7U;
        switch (k.keycode) {
        case VX_KEY_LEFT:
            d -= 1;
            break;
        case VX_KEY_RIGHT:
            d += 1;
            break;
        case VX_KEY_UP:
            d -= 7;
            break;
        case VX_KEY_DOWN:
            d += 7;
            break;
        case VX_KEY_HOME:
            d -= col;
            break;
        case VX_KEY_END:
            d += 6 - col;
            break;
        case VX_KEY_PAGE_UP:
            d = months_from(d, shift ? -12 : -1);
            break;
        case VX_KEY_PAGE_DOWN:
            d = months_from(d, shift ? 12 : 1);
            break;
        case VX_KEY_SPACE:
            if (shift || k.repeat) {
                return false;
            }
            choose(cursor_, false);
            return true;
        case VX_KEY_ENTER:
        case VX_KEY_KP_ENTER:
            if (shift || k.repeat) {
                return false;
            }
            choose(cursor_, true);
            return true;
        default:
            return false;
        }
        move_cursor(d);
        return true;
    }
    bool on_mouse_down(const MouseEvent &e) override {
        if (e.button != VX_MOUSE_LEFT) {
            return false;
        }
        if (contains(prev_rect(), e.pos)) {
            move_cursor(months_from(cursor_, -1));
            return false;
        }
        if (contains(next_rect(), e.pos)) {
            move_cursor(months_from(cursor_, 1));
            return false;
        }
        const long c = cell_at(e.pos);
        if (c >= 0) {
            const int64_t d = first_cell() + c;
            if (d >= min_ && d <= max_) {
                cursor_ = d;
                choose(d, e.clicks >= 2);
            }
        }
        return false;
    }
    void on_mouse_move(vx_point p) override {
        const long c = cell_at(p);
        if (c != hot_) {
            hot_ = c;
            invalidate();
        }
    }
    void on_hover(bool inside) override {
        if (!inside && hot_ >= 0) {
            hot_ = -1;
        }
        vx_widget::on_hover(inside);
    }

    void paint(Painter &p) override {
        const Theme &t = theme();
        const float r = std::max(t.control_radius, 6.0f);
        p.bordered(frame, r, t.surface, t.surface_border);
        const vx_color saved = p.bg;
        p.bg = t.surface;
        today_ = today_days();
        const bool on = is_enabled_in_tree();
        header_.update(text_context(), font(1.0f, VX_FONT_WEIGHT_SEMIBOLD), month_title(), -1.0f);
        const vx_size hs = header_.size();
        p.text(header_, vx_point{frame.x + std::round((frame.width - hs.width) * 0.5f), frame.y + kPad + std::round((kHeader - 8.0f - hs.height) * 0.5f)},
               on ? t.text : t.text_disabled);
        p.icon(Icon::ChevronLeft, center(prev_rect()), t.text_secondary);
        p.icon(Icon::ChevronRight, center(next_rect()), t.text_secondary);
        // Weekday titles in the locale's order.
        const uint32_t first = first_weekday();
        if (titles_.size() != 7) {
            titles_.clear();
            titles_.resize(7);
            const std::string loc = locale();
            for (uint32_t i = 0; i < 7; ++i) {
                char buf[32];
                vx_locale_weekday_name(loc.c_str(), (first + i) % 7U, VX_NAME_SHORT, buf, sizeof(buf));
                title_text_[i] = buf;
            }
        }
        const float ty = frame.y + kPad + kHeader;
        for (size_t i = 0; i < 7; ++i) {
            titles_[i].update(text_context(), font(0.85f), title_text_[i], -1.0f);
            const vx_size s = titles_[i].size();
            const float x = frame.x + kPad + static_cast<float>(i) * kCellW;
            p.text(titles_[i], vx_point{x + std::round((kCellW - s.width) * 0.5f), ty + std::round((kTitles - s.height) * 0.5f)},
                   t.text_secondary);
        }
        if (cells_text_.size() != static_cast<size_t>(kCells)) {
            cells_text_.clear();
            cells_text_.resize(static_cast<size_t>(kCells));
        }
        int32_t cy = 0;
        uint32_t cm = 0;
        uint32_t cd = 0;
        civil_from_days(cursor_, cy, cm, cd);
        const int64_t base = first_cell();
        for (long i = 0; i < kCells; ++i) {
            const vx_rect cr = cell_rect(i);
            if (empty(intersect(cr, p.damage))) {
                continue;
            }
            const int64_t d = base + i;
            int32_t y = 0;
            uint32_t m = 0;
            uint32_t day = 0;
            civil_from_days(d, y, m, day);
            const bool in_month = m == cm && y == cy;
            const bool allowed = d >= min_ && d <= max_;
            const vx_rect box = inset(cr, 2.0f, 1.0f);
            vx_color fg = !on || !allowed ? t.text_disabled : (in_month ? t.text : t.text_secondary);
            p.bg = t.surface;
            if (d == value_) {
                p.round(box, t.control_radius, on ? t.accent : t.text_disabled);
                p.bg = t.accent;
                fg = t.accent_text;
            } else if (i == hot_ && allowed) {
                p.round(box, t.control_radius, t.control_hover);
                p.bg = t.control_hover;
            }
            if (d == cursor_ && has_focus()) {
                p.outline(box, d == value_ ? t.accent_text : t.accent, window->focus_visible ? 2.0f : 1.0f);
            }
            if (d == today_) {
                p.fill(vx_rect{box.x + box.width * 0.5f - 6.0f, box.y + box.height - 4.0f, 12.0f, 2.0f},
                       d == value_ ? t.accent_text : t.accent);
            }
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%u", static_cast<unsigned>(day));
            TextBlock &b = cells_text_[static_cast<size_t>(i)];
            b.update(text_context(), font(0.93f), buf, -1.0f);
            const vx_size s = b.size();
            p.text(b, vx_point{cr.x + std::round((cr.width - s.width) * 0.5f), cr.y + std::round((cr.height - s.height) * 0.5f)}, fg);
        }
        p.bg = saved;
    }

    void placed_self(vx_point &offset) override {
        (void)offset;
        sync_nodes();
    }
    void update_a11y() override {
        vx_widget::update_a11y();
        if (a11y != nullptr) {
            vx_a11y_node_set_label(a11y, has_label_override ? a11y_label_override.c_str() : month_title().c_str());
        }
        sync_nodes();
    }
    vx_a11y_node *a11y_focus_node() override {
        const long c = static_cast<long>(cursor_ - first_cell());
        if (c >= 0 && c < static_cast<long>(cells_.size())) {
            return cells_[static_cast<size_t>(c)];
        }
        return a11y;
    }
    bool owns_a11y_node(vx_a11y_node_id id) const override {
        if (vx_widget::owns_a11y_node(id)) {
            return true;
        }
        for (vx_a11y_node *n : {grid_, prev_, next_}) {
            if (n != nullptr && vx_a11y_node_get_id(n) == id) {
                return true;
            }
        }
        return cell_of(id) >= 0;
    }
    bool on_a11y_action(const A11yAction &a) override {
        if (prev_ != nullptr && a.target == vx_a11y_node_get_id(prev_) && a.action == VX_A11Y_ACTION_CLICK) {
            move_cursor(months_from(cursor_, -1));
            return true;
        }
        if (next_ != nullptr && a.target == vx_a11y_node_get_id(next_) && a.action == VX_A11Y_ACTION_CLICK) {
            move_cursor(months_from(cursor_, 1));
            return true;
        }
        if (const long c = cell_of(a.target); c >= 0) {
            const int64_t d = first_cell() + c;
            if (d < min_ || d > max_) {
                return false;
            }
            if (a.action == VX_A11Y_ACTION_CLICK) {
                cursor_ = d;
                choose(d, false);
                return true;
            }
            if (a.action == VX_A11Y_ACTION_FOCUS) {
                if (can_focus()) {
                    window->set_focus(this, true);
                }
                move_cursor(d);
                return true;
            }
            return false;
        }
        return vx_widget::on_a11y_action(a);
    }

  private:
    std::string locale() const { return vx_app_get_locale(static_cast<const vx_app *>(&app())); }
    uint32_t first_weekday() const { return vx_locale_first_weekday(locale().c_str()); }
    std::string month_title() const {
        int32_t y = 0;
        uint32_t m = 0;
        uint32_t d = 0;
        civil_from_days(cursor_, y, m, d);
        char name[64];
        vx_locale_month_name(locale().c_str(), m, VX_NAME_WIDE, name, sizeof(name));
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%s %d", name, static_cast<int>(y));
        return buf;
    }
    std::string date_label(int64_t d) const {
        char buf[128];
        vx_format_date(locale().c_str(), d, VX_DATE_FULL, buf, sizeof(buf));
        return buf;
    }
    int64_t first_cell() const {
        int32_t y = 0;
        uint32_t m = 0;
        uint32_t d = 0;
        civil_from_days(cursor_, y, m, d);
        const int64_t first = days_from_civil(y, m, 1);
        return first - static_cast<int64_t>((weekday_of(first) + 7U - first_weekday()) % 7U);
    }
    static int64_t months_from(int64_t day, int n) {
        int32_t y = 0;
        uint32_t m = 0;
        uint32_t d = 0;
        civil_from_days(day, y, m, d);
        const int64_t months = static_cast<int64_t>(y) * 12 + (m - 1) + n;
        y = static_cast<int32_t>(months / 12);
        m = static_cast<uint32_t>(months % 12) + 1;
        if (y < 1 || y > 9999) {
            return day;
        }
        d = std::min(d, days_in_month(y, m));
        return days_from_civil(y, m, d);
    }
    void move_cursor(int64_t d) {
        d = std::clamp(d, min_, max_);
        if (d == cursor_) {
            return;
        }
        const int64_t before = first_cell();
        cursor_ = d;
        if (first_cell() != before) {
            cells_text_.clear();
            header_.reset();
        }
        sync_nodes();
        update_a11y();
        invalidate();
        if (has_focus()) {
            window->sync_a11y_focus();
        }
    }
    void choose(int64_t d, bool activate_too) {
        if (d < min_ || d > max_) {
            return;
        }
        const bool changed = d != value_;
        set_value(static_cast<double>(d), true);
        if (!changed) {
            invalidate();
        }
        if (activate_too) {
            emit(VX_WIDGET_ON_ACTIVATE);
        }
    }
    vx_rect cell_rect(long i) const {
        const float top = frame.y + kPad + kHeader + kTitles;
        return vx_rect{frame.x + kPad + static_cast<float>(i % 7) * kCellW, top + static_cast<float>(i / 7) * kCellH, kCellW,
                       kCellH};
    }
    vx_rect prev_rect() const { return vx_rect{frame.x + kPad, frame.y + kPad, 28.0f, kHeader - 8.0f}; }
    vx_rect next_rect() const { return vx_rect{frame.x + frame.width - kPad - 28.0f, frame.y + kPad, 28.0f, kHeader - 8.0f}; }
    static vx_point center(const vx_rect &r) { return vx_point{r.x + r.width * 0.5f, r.y + r.height * 0.5f}; }
    long cell_at(vx_point p) const {
        for (long i = 0; i < kCells; ++i) {
            if (contains(cell_rect(i), p)) {
                return i;
            }
        }
        return -1;
    }

    void build_nodes() {
        if (a11y == nullptr || grid_ != nullptr) {
            return;
        }
        if (vx_a11y_node_add_child(a11y, VX_A11Y_ROLE_BUTTON, &prev_) == VX_OK) {
            window->register_node(this, prev_);
            vx_a11y_node_add_action(prev_, VX_A11Y_ACTION_CLICK);
            vx_a11y_node_set_label(prev_, "Previous month");
        }
        if (vx_a11y_node_add_child(a11y, VX_A11Y_ROLE_BUTTON, &next_) == VX_OK) {
            window->register_node(this, next_);
            vx_a11y_node_add_action(next_, VX_A11Y_ACTION_CLICK);
            vx_a11y_node_set_label(next_, "Next month");
        }
        if (vx_a11y_node_add_child(a11y, VX_A11Y_ROLE_GRID, &grid_) != VX_OK) {
            grid_ = nullptr;
            return;
        }
        window->register_node(this, grid_);
        vx_a11y_node_set_table_size(grid_, 6, 7);
        for (long i = 0; i < kCells; ++i) {
            vx_a11y_node *c = nullptr;
            if (vx_a11y_node_add_child(grid_, VX_A11Y_ROLE_GRID_CELL, &c) != VX_OK) {
                break;
            }
            try {
                cells_.push_back(c);
            } catch (const std::bad_alloc &) {
                vx_a11y_node_remove(c);
                break;
            }
            vx_a11y_node_add_action(c, VX_A11Y_ACTION_CLICK);
            vx_a11y_node_set_table_index(c, static_cast<uint32_t>(i / 7), static_cast<uint32_t>(i % 7));
            window->register_node(this, c);
        }
        sync_nodes();
    }
    void sync_nodes() {
        if (grid_ == nullptr) {
            return;
        }
        vx_a11y_node_set_label(grid_, month_title().c_str());
        const vx_rect gr{frame.x + kPad, frame.y + kPad + kHeader + kTitles, 7.0f * kCellW, 6.0f * kCellH};
        vx_a11y_node_set_bounds(grid_, &gr);
        const vx_rect pr = prev_rect();
        const vx_rect nr = next_rect();
        if (prev_ != nullptr) {
            vx_a11y_node_set_bounds(prev_, &pr);
        }
        if (next_ != nullptr) {
            vx_a11y_node_set_bounds(next_, &nr);
        }
        const int64_t base = first_cell();
        for (size_t j = 0; j < cells_.size(); ++j) {
            const int64_t d = base + static_cast<int64_t>(j);
            vx_a11y_node *c = cells_[j];
            vx_a11y_node_set_label(c, date_label(d).c_str());
            uint32_t st = VX_A11Y_STATE_FOCUSABLE;
            if (d == value_) {
                st |= VX_A11Y_STATE_SELECTED;
            }
            if (d < min_ || d > max_ || !is_enabled_in_tree()) {
                st |= VX_A11Y_STATE_DISABLED;
            }
            vx_a11y_node_set_state(c, st);
            const vx_rect cr = cell_rect(static_cast<long>(j));
            vx_a11y_node_set_bounds(c, &cr);
        }
        window->a11y_dirty = true;
    }
    void drop_nodes() {
        for (vx_a11y_node *c : cells_) {
            window->unregister_node(c);
        }
        cells_.clear();
        for (vx_a11y_node **n : {&prev_, &next_, &grid_}) {
            if (*n != nullptr) {
                window->unregister_node(*n);
                vx_a11y_node_remove(*n);
                *n = nullptr;
            }
        }
    }
    long cell_of(vx_a11y_node_id id) const {
        for (size_t j = 0; j < cells_.size(); ++j) {
            if (vx_a11y_node_get_id(cells_[j]) == id) {
                return static_cast<long>(j);
            }
        }
        return -1;
    }

    int64_t value_;
    int64_t cursor_ = 0;
    int64_t today_ = 0;
    int64_t min_ = kMinDay;
    int64_t max_ = kMaxDay;
    long hot_ = -1;
    TextBlock header_;
    std::vector<TextBlock> titles_;
    std::string title_text_[7];
    std::vector<TextBlock> cells_text_;
    vx_a11y_node *grid_ = nullptr;
    vx_a11y_node *prev_ = nullptr;
    vx_a11y_node *next_ = nullptr;
    std::vector<vx_a11y_node *> cells_;
};

} // namespace

std::unique_ptr<vx_widget> make_calendar(UiWindow *window) { return std::make_unique<Calendar>(window); }

} // namespace vexel::ui
