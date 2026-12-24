// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2) internal declarations. Private to src/framework.
//
// Layering rule: this file and everything under src/framework/ include only
// public headers from include/miyov/ plus the C++ standard library. Layer 1
// is used exclusively through its C11 ABI (the `layering` test enforces it).
//
// Structure:
//   app.cpp               mv_app, the run loop, posted tasks, timers, shortcuts
//   theme.cpp             built-in themes, token resolution
//   signal.cpp            reactive signals and widget bindings
//   paint.cpp             Painter (canvas + theme + text), icons, text blocks
//   ui_window.cpp         mv_ui_window: chrome presets, event routing, focus
//                         ring, layout and dirty-rect passes, accessibility
//   widget.cpp            mv_widget base class and the widget C API
//   widgets_basic.cpp     containers, Label, Button, Checkbox, Toggle,
//                         RadioGroup, Slider, custom (plugin) widgets
//   widget_text_input.cpp TextInput
//   widgets_scroll.cpp    ScrollView, ListView
//   widgets_popup.cpp     Dropdown, Modal, ContextMenu
//
// Phase 4 widget pack:
//   widgets_pack.cpp      ProgressBar, Tooltip, Image, Splitter, TabView
//   widget_tree_view.cpp  TreeView
//   widget_table.cpp      Table
//   widgets_menu.cpp      MenuBar, Menu
//   widget_spin_box.cpp   SpinBox (NumberInput)
//   widget_text_area.cpp  TextArea
//   widgets_pickers.cpp   DatePicker, ColorPicker
//
// Phase 6 widget pack 2 and app features:
//   widgets_pack2.cpp     Toolbar, StatusBar, GroupBox, Card, Expander,
//                         Accordion, Hyperlink, Spinner, Separator
//   widget_toast.cpp      Toast
//   widget_combo_box.cpp  ComboBox (editable, autocomplete)
//   widget_calendar.cpp   Calendar
//   animation.cpp         animations, easing, enter/exit transitions
//   style.cpp             accent colors, desktop appearance, named styles
//   model.cpp             model/view binding for lists, tables, trees
//   i18n.cpp, i18n_data.inc  translations, plural rules, number and date formats
//   print_ui.cpp          print preview and printing documents
//   inspector.cpp         widget inspector
//
// Phase 5 desktop integration:
//   desktop_ui.cpp        owned windows, moving widgets between windows,
//                         pop-out windows, widget drag and drop (pointer,
//                         OS hand-off, keyboard alternative)
//   dialogs_ui.cpp        native dialogs with built-in fallbacks

#pragma once

#include <miyov/miyov.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace miyov::ui {

class UiWindow;
class Painter;
struct App;
struct ModelBinding; // model.cpp
struct ModelBindingDeleter {
    void operator()(ModelBinding *b) const;
};

using Clock = std::chrono::steady_clock;
uint64_t now_ns();

// Start-up trace (MIYOV_STARTUP_TRACE=1): each mark records the time since the
// OS created the process; the list goes to stderr when the first frame is
// presented. Off (one cached flag test) unless the variable is set.
void startup_mark(const char *what);
// While the trace runs (until the first frame is presented): each widget's
// own paint time, by kind, summed into one "slowest kinds" mark after the
// widgets are drawn.
bool startup_tracing();
void startup_paint_time(uint32_t kind, double ms);
void startup_paint_summary();
// The kind's name as the inspector shows it ("Button", "Table", ...).
const char *widget_kind_name(uint32_t kind);

// ---- small helpers ----------------------------------------------------------

inline bool contains(const mv_rect &r, mv_point p) {
    return p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height;
}
inline bool empty(const mv_rect &r) { return !(r.width > 0.0f) || !(r.height > 0.0f); }
mv_rect intersect(const mv_rect &a, const mv_rect &b);
mv_rect unite(const mv_rect &a, const mv_rect &b);
inline mv_rect inset(const mv_rect &r, float dx, float dy) {
    return mv_rect{r.x + dx, r.y + dy, r.width - 2.0f * dx, r.height - 2.0f * dy};
}
inline bool same_rect(const mv_rect &a, const mv_rect &b) {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}
inline mv_color with_alpha(mv_color c, float a) { return mv_color{c.r, c.g, c.b, c.a * a}; }
mv_color mix(mv_color a, mv_color b, float t);
std::string utf8_copy(const char *s);
// Copy into a C buffer (NUL-terminated, cut at a code point), snprintf style.
size_t copy_out(const std::string &s, char *buffer, size_t size);

// ---- RAII wrappers for Layer 1 handles ----------------------------------------

struct LayoutDeleter {
    void operator()(mv_layout_node *n) const { mv_layout_node_destroy(n); }
};
struct TextLayoutDeleter {
    void operator()(mv_text_layout *l) const { mv_text_layout_destroy(l); }
};
using LayoutPtr = std::unique_ptr<mv_layout_node, LayoutDeleter>;
using TextLayoutPtr = std::unique_ptr<mv_text_layout, TextLayoutDeleter>;

// ---- themes -------------------------------------------------------------------

struct Theme {
    std::string name;
    mv_color window_bg{}, surface{}, surface_border{}, text{}, text_secondary{}, text_disabled{};
    mv_color accent{}, accent_text{}, control_bg{}, control_hover{}, control_pressed{}, control_border{};
    mv_color focus_ring{}, selection{}, selection_text{};
    mv_color titlebar_bg{}, titlebar_text{}, titlebar_inactive{}, caption_hover{}, caption_close_hover{};
    mv_color overlay{}, shadow{};
    mv_color link{};        // derived from the accent
    float control_radius = 4.0f;
    float titlebar_height = 32.0f;
    float font_size = 14.0f;
    std::string font_family; // empty: the window's (app or preset) family
    uint32_t font_weight = 0; // 0: regular
};

// Theme tokens by name (style.cpp): colors and numbers of a Theme.
mv_color *theme_color_slot(Theme &t, const std::string &token);
float *theme_number_slot(Theme &t, const std::string &token);
// Derive accent-based tokens (accent text, focus ring, selection, link).
void apply_accent(Theme &t, mv_color accent, bool dark);
// The app's accent (its own or the desktop's) and font size over `t`.
void apply_app_overrides(App &app, Theme &t);

void register_builtin_themes();
const char *builtin_theme_name(uint32_t chrome, uint32_t scheme);
// Resolve every token of `name` through mv_theme_lookup (plugins included);
// tokens it lacks come from `fallback` (a built-in theme).
void resolve_theme(const std::string &name, const char *fallback, Theme &out);
const char *preset_font_family(uint32_t chrome);

// ---- fonts and text -------------------------------------------------------------

// Fonts are cached per (family, size, weight) for the app's lifetime, so
// text layouts never outlive their font.
struct FontKey {
    std::string family;
    float size = 0.0f;
    uint32_t weight = 0;
    bool operator<(const FontKey &o) const {
        if (family != o.family) {
            return family < o.family;
        }
        if (size != o.size) {
            return size < o.size;
        }
        return weight < o.weight;
    }
};

// A piece of text and its shaped layout, rebuilt when the text, font or
// wrap width changes.
class TextBlock {
  public:
    // Returns true if the layout was rebuilt.
    bool update(mv_text_context *ctx, mv_font *font, const std::string &text, float max_width,
                uint32_t align = MV_TEXT_ALIGN_START);
    const mv_text_layout *layout() const { return layout_.get(); }
    const mv_font *font() const { return font_; }
    const std::string &text() const { return text_; }
    mv_size size() const { return size_; }
    float baseline() const { return baseline_; }
    void reset() {
        layout_.reset();
        font_ = nullptr;
    }

  private:
    TextLayoutPtr layout_;
    mv_font *font_ = nullptr;
    std::string text_;
    float max_width_ = -2.0f;
    uint32_t align_ = 0;
    mv_size size_{0.0f, 0.0f};
    float baseline_ = 0.0f;
};

// ---- drawing ---------------------------------------------------------------------

enum class Icon : int {
    Check = 0,
    ChevronDown,
    Close,
    Minimize,
    Maximize,
    Restore,
    ChevronRight,
    ChevronLeft,
    ChevronUp,
    Count
};

// Procedural line icons rasterized at the window's scale into one A8 strip.
class IconStrip {
  public:
    void build(float scale, float logical_size);
    void draw(mv_canvas *canvas, Icon icon, mv_point center, float scale, mv_color color) const;

  private:
    std::vector<uint8_t> pixels_;
    mv_image_view view_{};
    int32_t cell_ = 0;
    float built_scale_ = 0.0f;
    float built_size_ = 0.0f;
};

// Parts of the macOS preset's window buttons.
enum class Light : int {
    Disc = 0,
    Rim, // the slightly darker edge of the disc
    Close,
    Minimize,
    Zoom,
    Unzoom,
    Count
};

// The macOS preset's window buttons, rasterized at the window's scale into
// one A8 strip. All parts share one cell size, so symbols sit exactly in the
// middle of their disc.
class TrafficLights {
  public:
    void build(float scale);
    void draw(mv_canvas *canvas, Light light, mv_point center, float scale, mv_color color) const;

  private:
    std::vector<uint8_t> pixels_;
    mv_image_view view_{};
    int32_t cell_ = 0;
    float built_scale_ = 0.0f;
};

class Painter {
  public:
    Painter(mv_canvas *canvas_, float scale_, const Theme &theme_, IconStrip &icons_, IconStrip &small_icons_,
            mv_rect damage_)
        : canvas(canvas_), scale(scale_), theme(theme_), icons(icons_), small_icons(small_icons_), damage(damage_),
          bg(theme_.window_bg) {}

    mv_canvas *canvas;
    float scale;
    const Theme &theme;
    IconStrip &icons;       // caption buttons (10 px)
    IconStrip &small_icons; // checkmarks, chevrons (12 px)
    mv_rect damage;         // logical
    mv_color bg;            // what is behind the widget being painted
    uint32_t widgets_painted = 0;
    float opacity = 1.0f;         // multiplies every color's alpha (fades)
    mv_point offset{0.0f, 0.0f};  // added to every coordinate (slides)

    mv_color ink(mv_color c) const { return mv_color{c.r, c.g, c.b, c.a * opacity}; }
    mv_rect at(const mv_rect &r) const { return mv_rect{r.x + offset.x, r.y + offset.y, r.width, r.height}; }

    void fill(const mv_rect &r, mv_color c) const;
    void round(const mv_rect &r, float radius, mv_color c) const;
    // A rounded rectangle with a 1 px border: border color, then the fill inset.
    void bordered(const mv_rect &r, float radius, mv_color fill, mv_color border, float width = 1.0f) const;
    // Keyboard focus indicator around `r` (outside it).
    void focus_ring(const mv_rect &r, float radius) const;
    void shadow(const mv_rect &r, float radius, float blur, mv_point offset, mv_color c) const;
    void text(const TextBlock &block, mv_point at, mv_color color, const mv_rect *clip = nullptr) const;
    void icon(Icon i, mv_point center, mv_color color) const;
    // A 1 px outline of `r` (inside it).
    void outline(const mv_rect &r, mv_color c, float width = 1.0f) const;
    void push_clip(const mv_rect &r) const {
        const mv_rect a = at(r);
        mv_canvas_push_clip(canvas, &a);
    }
    void pop_clip() const { mv_canvas_pop_clip(canvas); }
};

// ---- widgets ------------------------------------------------------------------

struct Connection {
    uint32_t id = 0;
    uint32_t signal = 0;
    mv_widget_fn fn = nullptr;
    void *userdata = nullptr;
};

// A pending request from assistive technology, applied on the UI thread.
struct A11yAction {
    uint32_t action = 0;
    mv_a11y_node_id target = 0;
    std::string value;
    mv_a11y_text_position anchor{0, 0};
    mv_a11y_text_position focus{0, 0};
};

struct MouseEvent {
    mv_point pos{0.0f, 0.0f}; // logical window coordinates
    uint32_t button = 0;
    uint32_t clicks = 1;
    uint32_t modifiers = 0;
};

constexpr uint32_t kModMask = MV_MOD_SHIFT | MV_MOD_CTRL | MV_MOD_ALT | MV_MOD_SUPER;
constexpr float kWheelStep = 48.0f;
constexpr float kScrollBarWidth = 6.0f;
constexpr float kScrollBarHit = 12.0f;

// Vertical scroll state and the overlay scroll bar of scrolling widgets
// (ScrollView, ListView, TreeView, Table, TextArea).
class Scroller {
  public:
    float offset = 0.0f;
    float content = 0.0f;  // total height
    float viewport = 0.0f; // visible height
    bool dragging = false;
    float drag_start_y = 0.0f;
    float drag_start_offset = 0.0f;

    float max_offset() const { return content > viewport ? content - viewport : 0.0f; }
    bool clamp() {
        float c = offset < 0.0f ? 0.0f : offset;
        c = c > max_offset() ? max_offset() : c;
        const bool changed = c != offset;
        offset = c;
        return changed;
    }
    bool can_scroll() const { return content > viewport + 0.5f; }
    mv_rect thumb(const mv_rect &frame) const;
    bool over_bar(const mv_rect &frame, mv_point p) const {
        return can_scroll() && p.x >= frame.x + frame.width - kScrollBarHit && contains(frame, p);
    }
    void paint(Painter &p, const mv_rect &frame, bool hot) const;
    // Pointer y -> offset while dragging the thumb.
    void drag(const mv_rect &frame, float y);
    // Mouse down on the bar: starts a thumb drag (true) or pages toward the
    // pointer (false, offset changed).
    bool press(const mv_rect &frame, mv_point p, float page);
};

// Calendar helpers (DatePicker): days since 1970-01-01 <-> civil dates.
int64_t days_from_civil(int32_t year, uint32_t month, uint32_t day);
void civil_from_days(int64_t days, int32_t &year, uint32_t &month, uint32_t &day);
bool valid_date(int32_t year, uint32_t month, uint32_t day);
uint32_t days_in_month(int32_t year, uint32_t month);

// "Ctrl+Shift+S" for a key and modifiers (menu shortcuts, a11y).
std::string shortcut_text(uint32_t key, uint32_t modifiers);
// "&File" -> "File", the mnemonic's key (MV_KEY_F, or 0) and the byte of
// the underlined letter in the result. "&&" is a literal "&".
std::string strip_mnemonic(const std::string &text, uint32_t *out_key, size_t *out_underline_byte);

} // namespace miyov::ui

// The widget base class. The C API's mv_widget handle is this object; each
// kind of widget derives from it.
struct mv_widget {
    mv_widget(uint32_t kind, miyov::ui::UiWindow *window);
    mv_widget(const mv_widget &) = delete;
    mv_widget &operator=(const mv_widget &) = delete;
    virtual ~mv_widget();

    // ---- identity and tree --------------------------------------------------
    uint32_t kind;
    miyov::ui::UiWindow *window; // non-owning; the window outlives its widgets
    mv_widget *parent = nullptr; // non-owning
    std::vector<std::unique_ptr<mv_widget>> children;
    bool overlay = false; // MODAL / CONTEXT_MENU: own layout root, drawn on top

    // ---- layout -------------------------------------------------------------
    mv_layout_node *node = nullptr; // owned (destroyed in ~mv_widget after detaching)
    mv_rect frame{0.0f, 0.0f, 0.0f, 0.0f};   // absolute logical window coordinates
    mv_rect visible{0.0f, 0.0f, 0.0f, 0.0f}; // frame clipped by scrolling ancestors
    bool placed = false;
    // Layout node that receives in-flow children (scroll views and dialogs
    // keep their content in a separate root).
    virtual mv_layout_node *content_node() { return node; }

    // ---- state --------------------------------------------------------------
    std::string text;
    std::string placeholder;
    std::string a11y_label_override;
    bool has_label_override = false;
    bool enabled = true;
    bool shown = true;
    bool hovered = false;
    bool pressed = false;
    std::vector<std::string> items;
    std::vector<miyov::ui::Connection> connections;
    mv_signal *bindings[5] = {nullptr, nullptr, nullptr, nullptr, nullptr};
    uint32_t binding_subs[5] = {0, 0, 0, 0, 0};
    mv_widget *context_menu = nullptr; // non-owning

    // ---- drag and drop (desktop_ui.cpp) -------------------------------------
    mv_drag_source_desc drag_source{}; // provide == nullptr: not a source
    uint32_t drop_formats = 0;         // 0: not a drop target
    mv_drop_fn drop_fn = nullptr;
    void *drop_userdata = nullptr;

    // ---- Phase 6 --------------------------------------------------------------
    float opacity = 1.0f;
    mv_point translation{0.0f, 0.0f};
    std::string style_name;             // mv_widget_set_style_name
    mutable const miyov::ui::Theme *theme_cache = nullptr;
    mutable uint64_t theme_cache_key = ~0ULL;
    uint32_t transition = 0;            // enum mv_transition
    uint32_t transition_ms = 0;
    uint32_t transition_easing = 0;
    bool exiting = false;               // an exit transition is running
    bool destroy_after_exit = false;
    std::string text_key_context;       // mv_widget_set_text_key
    std::string text_key;
    bool has_text_key = false;
    std::unique_ptr<miyov::ui::ModelBinding, miyov::ui::ModelBindingDeleter> model_binding;
    // A node inside this widget (or its descendants) screen readers should
    // see focused instead of the focused descendant's own (combo box
    // suggestions while the text field keeps the keyboard).
    virtual mv_a11y_node *a11y_active_descendant() { return nullptr; }
    // The app's locale changed (calendars relabel).
    virtual void locale_changed() {}
    // Model binding (model.cpp): the widget shows `count` rows read from
    // its binding. Lists, tables and dropdowns implement it.
    virtual bool accepts_model() const { return false; }
    // Drawing offset of the widget itself and its ancestors.
    mv_point paint_offset() const;
    // How far the widget draws outside its frame (logical px): focus rings
    // by default, a card's drop shadow. Damage and paint culling use it.
    virtual float paint_outset() const { return 4.0f; }
    // Called once the widget is in the tree (layout and a11y nodes exist):
    // widgets that build children of their own (an expander's content).
    virtual void attached() {}
    // Where mv_widget_create puts children (an expander's content column).
    virtual mv_widget *content_parent() { return this; }
    // What mv_widget_focus focuses (a combo box's text field).
    virtual mv_widget *focus_proxy() { return this; }
    // An EXPANDER child opened (accordions close the others).
    virtual void child_expanded(mv_widget *expander) { (void)expander; }
    // Toolbars: one Tab stop for all their items (the last focused one).
    virtual bool roving_focus() const { return false; }
    virtual mv_widget *roving_current() const { return nullptr; }
    virtual void descendant_focused(mv_widget *w) { (void)w; }
    // A descendant is being destroyed: drop pointers to it.
    virtual void widget_forgotten(mv_widget *w) { (void)w; }

    // ---- accessibility ------------------------------------------------------
    mv_a11y_node *a11y = nullptr; // owned by the window's tree
    virtual uint32_t a11y_role() const { return MV_A11Y_ROLE_GROUP; }
    // Label, value, state and actions; called after any change.
    virtual void update_a11y();
    // The node screen readers should see focused while this widget has focus.
    virtual mv_a11y_node *a11y_focus_node() { return a11y; }
    // A request whose target is this widget's node or one of its own extra
    // nodes (list rows, menu items). Returns true if handled.
    virtual bool on_a11y_action(const miyov::ui::A11yAction &action);
    // Extra node ids this widget answers for.
    virtual bool owns_a11y_node(mv_a11y_node_id id) const;

    // ---- behavior -----------------------------------------------------------
    virtual bool focusable() const { return false; }
    bool can_focus() const;
    virtual void paint(miyov::ui::Painter &p);
    virtual void paint_overlay(miyov::ui::Painter &p) { (void)p; }
    virtual bool measures() const { return false; }
    virtual mv_size measure(mv_size available) {
        (void)available;
        return mv_size{0.0f, 0.0f};
    }
    // After this widget's frame is final, before its children are placed:
    // scroll views lay out their content here. Returns the origin offset for
    // children (scrolling) through `child_offset`.
    virtual void placed_self(mv_point &child_offset) { (void)child_offset; }
    // Clip that children are confined to (scroll views); default none.
    virtual bool clips_children() const { return false; }
    virtual mv_widget *hit_test(mv_point p);
    virtual bool on_key(const mv_event_key &key) {
        (void)key;
        return false;
    }
    virtual bool on_text(const char *utf8) {
        (void)utf8;
        return false;
    }
    virtual void on_composition() {}
    virtual bool on_mouse_down(const miyov::ui::MouseEvent &e) {
        (void)e;
        return false;
    }
    virtual void on_mouse_up(const miyov::ui::MouseEvent &e) { (void)e; }
    virtual void on_mouse_drag(const miyov::ui::MouseEvent &e) { (void)e; }
    virtual void on_mouse_move(mv_point p) { (void)p; }
    virtual bool on_wheel(const mv_event_wheel &w, mv_point p) {
        (void)w;
        (void)p;
        return false;
    }
    virtual void on_hover(bool inside);
    virtual void on_focus(bool focused);
    virtual void on_theme_changed() {}
    // Initial layout style of a new widget (after the kind's defaults).
    virtual void default_style(mv_layout_style &style) { (void)style; }
    virtual void activate() {} // Space / Enter / a11y click

    // Value (see mv_widget_set_value).
    virtual bool has_value() const { return false; }
    virtual double get_value() const { return 0.0; }
    // Clamps; notifies ON_CHANGE and bound signals when it changed.
    virtual void set_value(double v, bool from_user) {
        (void)v;
        (void)from_user;
    }
    virtual void set_range(double min, double max, double step) {
        (void)min;
        (void)max;
        (void)step;
    }
    virtual void text_changed(bool from_user);
    virtual void items_changed() { relayout(); }
    virtual void placeholder_changed() { invalidate(); }
    // Overlay widgets.
    virtual bool open(const mv_point *at) {
        (void)at;
        return false;
    }
    virtual bool close() { return false; }
    virtual bool is_open() const { return false; }
    // Called when ancestors scroll so it is visible.
    virtual void scroll_to_show(const mv_rect &r) { (void)r; }
    virtual bool is_scroller() const { return false; }
    // An in-flow widget whose popup (dropdown list, calendar, palette) it
    // paints and hit-tests itself while it is an open overlay.
    virtual bool popup_in_self() const { return false; }
    // Context menus and menus: while open, screen readers follow their
    // highlighted item, and closing returns focus.
    virtual bool is_menu() const { return false; }
    // A key the focused descendant did not handle (Ctrl+Tab in a TabView).
    virtual bool on_ancestor_key(const mv_event_key &key) {
        (void)key;
        return false;
    }
    // Window-wide keys for registered widgets (UiWindow::key_hooks): menu
    // shortcuts, F10 and Alt+mnemonic for menu bars.
    virtual bool on_window_key(const mv_event_key &key) {
        (void)key;
        return false;
    }
    // Alt pressed and released alone (menu bars).
    virtual bool on_alt_tap() { return false; }

    // ---- helpers ------------------------------------------------------------
    void invalidate();           // repaint this widget's visible area
    void invalidate(const mv_rect &r);
    void relayout();             // size or content changed
    void emit(uint32_t signal);  // ON_* callbacks
    void notify_value_binding(); // two-way VALUE binding
    void notify_text_binding();  // two-way TEXT binding
    bool is_shown_in_tree() const;
    bool is_enabled_in_tree() const;
    bool has_focus() const;
    const std::string &a11y_label() const { return has_label_override ? a11y_label_override : text; }
    miyov::ui::App &app() const;
    const miyov::ui::Theme &theme() const;
    mv_font *font(float scale_size = 1.0f, uint32_t weight = MV_FONT_WEIGHT_REGULAR) const;
    mv_text_context *text_context() const;
    float control_height() const;
    void apply_style_defaults();
    void apply_binding(uint32_t property);
    void unbind_all();
};

// Custom (plugin) widgets need their own instance pointer for the C API.
namespace miyov::ui {

std::unique_ptr<mv_widget> make_widget(uint32_t kind, UiWindow *window);
std::unique_ptr<mv_widget> make_text_input(UiWindow *window);
std::unique_ptr<mv_widget> make_scroll_view(UiWindow *window);
std::unique_ptr<mv_widget> make_list_view(UiWindow *window);
std::unique_ptr<mv_widget> make_dropdown(UiWindow *window);
std::unique_ptr<mv_widget> make_modal(UiWindow *window);
std::unique_ptr<mv_widget> make_context_menu(UiWindow *window);
// Phase 4 widget pack.
std::unique_ptr<mv_widget> make_tab_view(UiWindow *window);
std::unique_ptr<mv_widget> make_tab_page(UiWindow *window);
std::unique_ptr<mv_widget> make_progress_bar(UiWindow *window);
std::unique_ptr<mv_widget> make_tooltip(UiWindow *window);
std::unique_ptr<mv_widget> make_image(UiWindow *window);
std::unique_ptr<mv_widget> make_splitter(UiWindow *window);
std::unique_ptr<mv_widget> make_tree_view(UiWindow *window);
std::unique_ptr<mv_widget> make_table(UiWindow *window);
std::unique_ptr<mv_widget> make_menu_bar(UiWindow *window);
std::unique_ptr<mv_widget> make_menu(UiWindow *window);
std::unique_ptr<mv_widget> make_spin_box(UiWindow *window);
std::unique_ptr<mv_widget> make_text_area(UiWindow *window);
std::unique_ptr<mv_widget> make_date_picker(UiWindow *window);
std::unique_ptr<mv_widget> make_color_picker(UiWindow *window);
// Phase 6 widget pack 2.
std::unique_ptr<mv_widget> make_pack2_widget(uint32_t kind, UiWindow *window);
std::unique_ptr<mv_widget> make_toast(UiWindow *window);
std::unique_ptr<mv_widget> make_combo_box(UiWindow *window);
std::unique_ptr<mv_widget> make_calendar(UiWindow *window);
mv_result toast_show(mv_widget *toast, const char *text, uint32_t duration_ms, bool urgent);
mv_result toast_set_action(mv_widget *toast, const char *label);
mv_result combo_box_set_completion(mv_widget *combo, uint32_t completion);
size_t combo_box_suggestion_count(const mv_widget *combo);
mv_result calendar_set_days(mv_widget *calendar, int64_t days);
int64_t calendar_days(const mv_widget *calendar);
// Attach a new widget under `parent` (layout node, a11y node, theme).
mv_result attach_widget(mv_widget *parent, std::unique_ptr<mv_widget> w, mv_widget **out);
// Widget pack APIs (each in its widget's file).
mv_result tab_view_add_page(mv_widget *tabs, const char *title, mv_widget **out_page);
mv_result tree_view_add_node(mv_widget *tree, uint32_t parent, const char *text, uint32_t *out_id);
mv_result tree_view_remove_node(mv_widget *tree, uint32_t id);
mv_result tree_view_clear(mv_widget *tree);
mv_result tree_view_set_node_text(mv_widget *tree, uint32_t id, const char *text);
size_t tree_view_get_node_text(const mv_widget *tree, uint32_t id, char *buffer, size_t size);
mv_result tree_view_set_expanded(mv_widget *tree, uint32_t id, bool expanded);
bool tree_view_is_expanded(const mv_widget *tree, uint32_t id);
size_t tree_view_node_count(const mv_widget *tree);
mv_result tree_view_scroll_to(mv_widget *tree, uint32_t id);
mv_result menu_bar_add_menu(mv_widget *bar, const char *title, mv_widget **out_menu);
mv_result menu_add_item(mv_widget *menu, const char *text, uint32_t key, uint32_t mods, uint32_t flags,
                        bool separator, uint32_t *out_index);
mv_result menu_set_item_flag(mv_widget *menu, uint32_t index, uint32_t flag, bool on);
bool menu_item_has_flag(const mv_widget *menu, uint32_t index, uint32_t flag);
mv_result splitter_set_vertical(mv_widget *splitter, bool vertical);
mv_result image_set_pixels(mv_widget *image, int32_t width, int32_t height, int32_t stride, const void *pixels,
                           bool premultiplied);
mv_result image_set_fit(mv_widget *image, uint32_t fit);
mv_result table_add_column(mv_widget *table, const char *title, float width);
size_t table_column_count(const mv_widget *table);
mv_result table_set_source(mv_widget *table, size_t rows, mv_table_text_fn fn, void *userdata);
mv_result table_scroll_to(mv_widget *table, size_t row);
size_t table_current_column(const mv_widget *table);
mv_result color_picker_set(mv_widget *picker, mv_color color);
mv_result color_picker_get(const mv_widget *picker, mv_color *out);
// ListView API (widgets_scroll.cpp).
mv_result list_view_set_source(mv_widget *list, size_t count, mv_list_text_fn fn, void *userdata);
mv_result list_view_scroll_to(mv_widget *list, size_t row);
std::unique_ptr<mv_widget> make_custom_widget(const mv_widget_class_vtable &vtable, UiWindow *window);
void *custom_instance(const mv_widget *w);
bool widget_class_vtable(mv_widget_class_id id, mv_widget_class_vtable &out);

// Measure trampoline for layout leaves.
mv_size measure_widget(mv_layout_node *node, mv_size available, void *userdata);

// ---- the framework window ----------------------------------------------------

struct Shortcut {
    uint32_t id = 0;
    uint32_t key = 0;
    uint32_t modifiers = 0;
    mv_shortcut_fn fn = nullptr;
    void *userdata = nullptr;
};

class UiWindow {
  public:
    UiWindow(App &app);
    ~UiWindow();
    UiWindow(const UiWindow &) = delete;
    UiWindow &operator=(const UiWindow &) = delete;

    mv_result init(const mv_ui_window_desc &desc);
    mv_result show();
    mv_result show_native(); // a11y attach and the OS show
    void finish_show();      // bounds, focus, first damage
    void destroy_resources(); // OS window closed
    void release_native();    // after close: drop the OS window and canvas; widgets stay valid

    App &app;
    mv_window *window = nullptr;
    mv_canvas *canvas = nullptr;
    mv_a11y_tree *a11y_tree = nullptr;
    std::unique_ptr<mv_widget> root;
    LayoutPtr root_node; // root->node, owned here as the layout root
    bool closed = false;

    // Geometry.
    float width = 0.0f;
    float height = 0.0f;
    float scale = 1.0f;
    bool active = true;
    bool maximized = false;
    uint32_t chrome = MV_CHROME_NATIVE;
    bool borderless = false;
    std::string title;

    // Theme in effect.
    Theme theme;
    uint64_t theme_generation = 0;
    // Themes of named styles over `theme` (style.cpp), rebuilt when the
    // theme or any style changes.
    std::map<std::string, std::unique_ptr<Theme>> styled_themes;
    uint64_t styled_key = 0;
    const Theme &styled_theme(const std::string &style_name);
    // Phase 6: toasts shown (bottom of the window, newest last).
    std::vector<mv_widget *> toasts;
    void layout_toasts();
    mv_font *last_font_ = nullptr; // font of the last theme refresh
    mv_font *fonts_prepared_for_ = nullptr; // last_font_ when prepare_fonts() last ran
    void prepare_fonts();
    void refresh_theme();
    std::string font_family() const;

    // Focus and input.
    mv_widget *focus = nullptr;
    bool focus_visible = false; // focus moved by keyboard: draw the ring
    mv_widget *hover = nullptr;
    mv_widget *capture = nullptr; // receives drags until the button is released
    std::vector<mv_widget *> overlays; // open overlays, topmost last
    std::vector<mv_widget *> focus_before_overlay;
    void set_focus(mv_widget *w, bool visible);
    void focus_next(bool backward);
    void collect_focusable(mv_widget *w, std::vector<mv_widget *> &out);
    void widget_destroyed(mv_widget *w);
    void open_overlay(mv_widget *w);
    void close_overlay(mv_widget *w);
    mv_widget *top_overlay() const { return overlays.empty() ? nullptr : overlays.back(); }

    std::vector<Shortcut> shortcuts;
    uint32_t next_shortcut_id = 1;

    // Widgets that see window-wide keys (menu bars, menus).
    std::vector<mv_widget *> key_hooks;
    bool alt_armed = false; // Alt is down and nothing else happened since

    // Access-key underlines in menu bars and menus, drawn the native way:
    // hidden until Alt is held or a menu is used from the keyboard, always
    // on when the OS says so (Windows "Underline access keys").
    bool alt_held = false;
    bool keyboard_cues = false; // menus opened or driven from the keyboard
    bool show_access_keys() const;
    void set_access_key_cues(bool alt, bool cues); // repaints menus on change
    bool menu_open() const;

    // Tooltips: at most one is shown; one may wait for its hover delay.
    mv_widget *tooltip_shown = nullptr;
    mv_widget *tooltip_pending = nullptr;
    uint32_t tooltip_timer = 0;
    mv_widget *tooltip_of(mv_widget *w) const; // nearest TOOLTIP child of w or its ancestors
    void hover_tooltip(mv_widget *hovered);
    void show_tooltip(mv_widget *tip);
    void hide_tooltip();
    void cancel_tooltip_timer();

    // Desktop integration (desktop_ui.cpp).
    UiWindow *owner = nullptr;     // owned window: stays above it
    mv_widget *drop_highlight = nullptr; // outlined drop target
    mv_widget *os_drop_widget = nullptr; // target under an OS drag
    uint32_t os_drop_answer = 0;
    uint32_t native_drop_formats = 0; // mv_window_set_drop_target
    mv_widget *drag_press = nullptr;  // drag source under a held button
    mv_point drag_press_at{0.0f, 0.0f};
    void set_drop_highlight(mv_widget *w);
    void paint_drop_highlight(Painter &p);
    void update_drop_formats();
    bool handle_drag_event(const mv_event &ev); // MV_EVENT_DRAG_*, DROP, DRAG_FINISHED
    bool drag_mouse_move(mv_point p);           // true: consumed by a widget drag
    bool drag_mouse_button(const mv_event_mouse &m);
    bool drag_key(const mv_event_key &k);
    bool close_requested(); // docks pop-outs, runs on_close
    std::function<void()> on_close;  // built-in dialogs: the close button answers
    std::shared_ptr<void> attachment; // state that lives as long as the window
    int input_blocked = 0;            // a built-in dialog owned by it is open

    // Event handling.
    bool handle_event(const mv_event &ev);
    bool handle_key(const mv_event_key &key);
    bool route_key(const mv_event_key &key); // focus, overlays, hooks, shortcuts
    void handle_mouse_move(mv_point p);
    void handle_mouse_button(const mv_event_mouse &m);
    void handle_wheel(const mv_event_wheel &w);
    mv_widget *hit(mv_point p);

    // Layout, damage and painting.
    bool layout_dirty = true;
    mv_rect pending_damage{0.0f, 0.0f, 0.0f, 0.0f}; // logical, since the last flush
    mv_rect flushed_damage{0.0f, 0.0f, 0.0f, 0.0f}; // sent to the OS, not painted yet
    // The same damage as up to kDamageParts separate rects, since the last
    // paint: two small areas far apart (a toolbar fading while a card slides)
    // are repainted on their own instead of as their bounding box.
    static constexpr size_t kDamageParts = 3;
    mv_rect damage_parts[kDamageParts] = {};
    size_t damage_part_count = 0;
    // A modal just opened: the next frame dims what is already on screen
    // instead of repainting every widget under it (only the parts that
    // changed are repainted, then the overlays are drawn over all of it).
    bool dim_pending = false;
    void request_dim();
    void request_layout();
    void damage(const mv_rect &r);
    void flush(); // layout if needed, then push damage to miyov-window
    void layout_now();
    void place(mv_widget *w, mv_point origin, const mv_rect &clip);
    void layout_overlay(mv_widget *w);
    void paint(const mv_irect &damage);
    void paint_widget(mv_widget *w, Painter &p);
    mv_ui_frame_stats stats{};
    uint64_t input_pending_ns = 0;
    double unpainted_layout_ms = 0.0;

    // Chrome presets.
    struct CaptionButton {
        mv_rect rect{};
        uint32_t region = MV_HIT_CLIENT;
        mv_a11y_node *a11y = nullptr;
    };
    CaptionButton caption[3]; // minimize, maximize, close
    int caption_hover = -1;
    float titlebar_height() const;
    mv_rect content_rect() const;
    void layout_chrome();
    void paint_chrome(Painter &p);
    uint32_t chrome_hit_test(mv_point p);
    mv_result set_chrome(uint32_t preset);
    TextBlock title_text;
    IconStrip icons;
    IconStrip small_icons;
    TrafficLights lights; // built when the macOS preset is first painted

    // Accessibility.
    std::unordered_map<mv_a11y_node_id, mv_widget *> node_owner;
    std::mutex a11y_mutex;
    std::vector<A11yAction> a11y_queue; // guarded by a11y_mutex
    void register_node(mv_widget *w, mv_a11y_node *n);
    void unregister_node(mv_a11y_node *n);
    void process_a11y_actions();
    void sync_a11y_focus();
    void update_a11y_window_bounds();
    bool a11y_dirty = false;
    void publish_a11y();
};

// ---- Phase 6 app state ---------------------------------------------------------

struct Animation {
    uint32_t id = 0;
    mv_animation_desc desc{};
    Clock::time_point start{};   // when the delay ends
    bool resolved = false;       // `from` read from the property
    double from = 0.0;
    double value = 0.0;
    uint32_t run = 0;            // repeats done
    bool done = false;
    bool transition_exit = false; // hide or destroy the widget at the end
};

struct AnimationClock {
    std::vector<Animation> list;
    uint32_t next_id = 1;
    bool running = false;             // the clock, while any animation runs
    Clock::time_point next_frame{};   // when it ticks
    Clock::duration interval{};       // one frame of the fastest monitor
    Clock::time_point check_rate{};   // when to ask for that rate again
    uint64_t frames = 0;
    uint32_t mode = MV_ANIMATIONS_SYSTEM;
    Clock::duration skew{};      // mv_app_advance_animations
    bool ticking = false;
};
void animation_tick(App &app);
void animation_frame_due(App &app); // from the event loop: ticks when it is time
void animations_widget_gone(App &app, mv_widget *w);
bool animations_enabled(const App &app);
// Enter / exit transitions of mv_widget_set_visible.
bool transition_visibility(mv_widget *w, bool visible);
void set_visible_now(mv_widget *w, bool visible); // no transition
void model_widget_gone(App &app, mv_widget *w);
void model_signal_gone(App &app, mv_signal *s);
void animations_signal_gone(App &app, mv_signal *s);
void model_view_changed(mv_widget *w); // a bound view's ON_CHANGE

struct I18n;
struct I18nDeleter {
    void operator()(I18n *p) const;
};
struct Inspector;
struct InspectorDeleter {
    void operator()(Inspector *p) const;
};
void inspector_window_gone(App &app, UiWindow *w);
void toast_forget(UiWindow *w, mv_widget *gone);
void inspector_target_changed(UiWindow *w); // the target repainted
void inspector_widget_gone(App &app, mv_widget *w);
// The overlay the inspector draws on its target (bounds outline).
void inspector_paint_target(UiWindow *w, Painter &p);
bool inspector_pick(UiWindow *w, mv_point p); // true: consumed by Pick
bool inspector_key(UiWindow *w, const mv_event_key &k); // Ctrl+Shift+I
void locale_changed_all(App &app);           // relabel and re-translate
void apply_language(App &app, UiWindow &w);  // tell screen readers the texts' language
void model_destroy_all(App &app);
void styles_destroy_all(App &app);

// ---- the application ---------------------------------------------------------

struct Timer {
    uint32_t id = 0;
    Clock::time_point due{};
    uint32_t interval_ms = 0;
    mv_app_task_fn fn = nullptr;
    void *userdata = nullptr;
};

struct Task {
    mv_app_task_fn fn = nullptr;
    void *userdata = nullptr;
};

struct App {
    std::string name;
    uint32_t chrome = MV_CHROME_NATIVE;
    std::string theme; // explicit theme, or empty for automatic
    uint32_t scheme = MV_COLOR_SCHEME_LIGHT;
    std::string font_family; // empty = per preset
    std::atomic<bool> quit_requested{false};
    std::atomic<int32_t> exit_code{0};

    mv_text_context *text = nullptr;
    std::map<FontKey, mv_font *> fonts;      // requested chain -> font (aliases allowed)
    std::map<FontKey, mv_font *> faces;      // resolved primary face -> font
    std::vector<mv_font *> owned_fonts;      // each font once
    mv_font *font(const std::string &family, float size, uint32_t weight);

    // Desktop integration (desktop_ui.cpp). Declared before `windows` so
    // they outlive the widgets that report to them while windows close.
    struct PopOut {
        mv_widget *widget = nullptr;   // the widget that moved
        UiWindow *window = nullptr;    // the pop-out window
        UiWindow *home_window = nullptr;
        mv_widget *home_parent = nullptr; // where it docks back
        size_t home_index = 0;
        mv_rect home_size{0.0f, 0.0f, 0.0f, 0.0f};
    };
    std::vector<PopOut> popouts;
    struct WidgetDrag {
        bool active = false;
        bool keyboard = false;
        bool os = false;              // handed to the OS (mv_window_start_drag)
        mv_widget *source = nullptr;
        UiWindow *source_window = nullptr;
        std::string text;
        bool has_text = false;
        std::vector<std::string> files;
        uint32_t actions = 0;
        uint32_t formats = 0;
        // Pointer drags: the target under the pointer and its answer.
        mv_widget *target = nullptr;
        uint32_t answer = 0;
        // Keyboard drags: accepting targets in focus order, and the current one.
        std::vector<mv_widget *> candidates;
        size_t current = 0;
    };
    WidgetDrag drag;
    std::shared_ptr<int> life = std::make_shared<int>(0); // expires with the app
    bool quit_on_last_window = true;
    bool loop_retained = false;
    std::vector<UiWindow *> closing_popouts; // destroyed after the event
    void widget_gone(mv_widget *w);
    void forget_in_drag(mv_widget *w);
    void window_gone(UiWindow *w);
    void end_drag(uint32_t action);
    void destroy_closed_popouts();

    std::vector<std::unique_ptr<mv_ui_window>> windows;
    std::vector<std::unique_ptr<mv_signal>> signals;

    std::mutex task_mutex;
    std::vector<Task> tasks; // guarded by task_mutex
    std::vector<Timer> timers;
    uint32_t next_timer_id = 1;
    std::vector<Shortcut> shortcuts;
    uint32_t next_shortcut_id = 1;

    int batch_depth = 0;
    std::vector<mv_signal *> batch_pending;
    int notify_depth = 0;

    // Idle trims (see mv_canvas_trim): one second after the last frame, and
    // after MIYOV_GPU_IDLE_RELEASE_SECONDS (default 10) so Direct2D can
    // release the GPU device.
    bool trim_pending = false;
    Clock::time_point trim_at{};
    bool long_trim_pending = false;
    bool first_frame_presented = false; // for the start-up trace
    Clock::time_point long_trim_at{};
    double gpu_release_after = 10.0;
    void frame_presented();
    void trim_soon();

    void run_tasks();
    void run_timers();
    void run_trims();
    void flush_windows();
    uint64_t next_wait_ns() const;
    void themes_changed();

    // ---- Phase 6 (animation.cpp, style.cpp, model.cpp, i18n.cpp, inspector.cpp)
    AnimationClock animations;
    // Theming.
    uint32_t follow_system = MV_FOLLOW_ACCENT | MV_FOLLOW_REDUCED_MOTION;
    bool has_accent_override = false;
    mv_color accent_override{};
    mv_appearance desktop{};        // last appearance read from the desktop
    bool desktop_read = false;
    uint32_t appearance_watch = 0;
    float font_size_override = 0.0f;
    std::vector<std::unique_ptr<mv_style>> styles;
    uint64_t style_generation = 1;
    void ensure_appearance();       // read the desktop once, start watching
    void appearance_changed(const mv_appearance &a);
    bool dark() const { return scheme == MV_COLOR_SCHEME_DARK; }
    // Models.
    std::vector<std::unique_ptr<mv_model>> models;
    // Localization.
    std::unique_ptr<I18n, I18nDeleter> i18n;
    I18n &i18n_state();
    // Inspector.
    std::unique_ptr<Inspector, InspectorDeleter> inspector;
    // Expires with the app: work finishing later (print jobs) checks it.
    std::shared_ptr<int> life_token = std::make_shared<int>(0);
    bool inspector_shortcut = false;
    uint32_t inspector_shortcut_id = 0;
    // Widgets went away (animations and models drop them).
    void widget_gone_phase6(mv_widget *w);
    ~App();
};


// Signals (signal.cpp).
void signal_bind(mv_widget *w, uint32_t property, mv_signal *s);
void signal_unbind(mv_widget *w, uint32_t property);
void destroy_all_signals(App &app);

} // namespace miyov::ui

// The C handles are the C++ objects themselves.
struct mv_app : miyov::ui::App {};

struct mv_ui_window : miyov::ui::UiWindow {
    explicit mv_ui_window(miyov::ui::App &a) : UiWindow(a) {}
};

struct mv_style {
    miyov::ui::App *app = nullptr;
    std::string name;
    std::string base;
    std::map<std::string, mv_color> colors;
    std::map<std::string, float> numbers;
    bool has_family = false;
    std::string family;
    float size = 0.0f;
    uint32_t weight = 0;
};

struct mv_model {
    miyov::ui::App *app = nullptr;
    uint32_t columns = 1;
    std::vector<std::string> titles;
    uint32_t display_column = 0;
    struct Row {
        uint32_t id = 0;
        uint32_t parent = 0;
        uint64_t seq = 0; // insertion order
        std::vector<std::string> cells;
        std::vector<uint32_t> children;
    };
    std::unordered_map<uint32_t, Row> rows;
    std::vector<uint32_t> top;
    uint32_t next_id = 1;
    uint64_t next_seq = 1;
    int32_t sort_column = -1;
    bool sort_descending = false;
    mv_signal *filter = nullptr;
    uint32_t filter_subscription = 0;
    int32_t filter_column = -1;
    std::string filter_text; // lowercased
    std::vector<uint32_t> visible;            // top-level rows passing the filter
    std::unordered_map<uint32_t, bool> shown; // tree: row -> passes or has a passing descendant
    mv_signal *count_signal = nullptr;
    struct Subscriber {
        uint32_t id = 0;
        mv_model_fn fn = nullptr;
        void *userdata = nullptr;
    };
    std::vector<Subscriber> subscribers;
    uint32_t next_subscription = 1;
    std::vector<mv_widget *> views;
    int notifying = 0;
};

struct mv_signal {
    miyov::ui::App *app = nullptr;
    uint32_t kind = MV_SIGNAL_NUMBER;
    double number = 0.0;
    std::string text;
    struct Subscriber {
        uint32_t id = 0;
        mv_signal_fn fn = nullptr;
        void *userdata = nullptr;
    };
    std::vector<Subscriber> subscribers;
    uint32_t next_subscription = 1;
    struct Binding {
        mv_widget *widget = nullptr;
        uint32_t property = 0;
        uint32_t id = 0;
    };
    std::vector<Binding> bound;
    std::vector<mv_signal *> deps;       // computed: what it reads
    std::vector<mv_signal *> dependents; // computed signals that read it
    mv_signal_compute_fn compute = nullptr;
    void *compute_userdata = nullptr;
    bool batch_pending = false;
};
