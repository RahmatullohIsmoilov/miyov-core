// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Library mode (Layer 1 only): a small multi-line, multi-script text editor
// for checking Phase 2 by hand. It uses every Phase 2 module directly:
//
//   miyov-text    shaping, wrapping, bidi carets, selection rects, glyphs
//   miyov-render  glyph atlas quads on the canvas (any backend)
//   miyov-window  text input, IME composition (IMM32, XIM/IBus/Fcitx,
//                 text-input-v3), caret rect for the candidate window
//   miyov-a11y    the editor and its toolbar button published to Narrator /
//                 Accessibility Insights (UI Automation) and Orca (AT-SPI)
//
// Keys: arrows (visual left/right, bidi aware), Ctrl+arrows (words),
// Up/Down, Home/End, Shift to select, Ctrl+A, Backspace/Delete, Enter, Tab.
// Mouse: click to place the caret, drag to select, wheel to scroll.
// Toolbar: "Clear" button (also invokable from a screen reader).
//
// The loop blocks in mv_wait_events(MV_WAIT_FOREVER) whenever nothing
// changes, and only invalidated areas are repainted, so idle stays at 0%.
//
// Window chrome: borderless with a drawn title bar (Windows 11 caption
// buttons on Windows, a GNOME-style header bar on Linux); --chrome picks
// another style or the OS frame.
//
// Usage: text_editor [--frames N] [--file PATH] [--font "Family, ..."]
//                    [--chrome win11|linux|macos|native]
//   --frames N   close after N painted frames (smoke test)
//   --file PATH  open a UTF-8 text file instead of the built-in sample

#include <miyov/a11y.h>
#include <miyov/miyov.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

const char *kSample =
    "MiyovUI text editor: type, select, and use your input method here.\n"
    "Русский текст, ελληνικά, and English in one line.\n"
    "\xD8\xA7\xD9\x84\xD8\xB9\xD8\xB1\xD8\xA8\xD9\x8A\xD8\xA9 \xD9\x85\xD9\x86 "
    "\xD8\xA7\xD9\x84\xD9\x8A\xD9\x85\xD9\x8A\xD9\x86 with English 2026 inside.\n"
    "\xD7\xA2\xD7\x91\xD7\xA8\xD7\x99\xD7\xAA \xD7\x95\xD7\x92\xD7\x9D MiyovUI.\n"
    "\xE0\xA4\xB9\xE0\xA4\xBF\xE0\xA4\xA8\xE0\xA5\x8D\xE0\xA4\xA6\xE0\xA5\x80 "
    "\xE0\xA4\xAE\xE0\xA5\x87\xE0\xA4\x82 \xE0\xA4\xB2\xE0\xA4\xBF\xE0\xA4\x96\xE0\xA4\xBE.\n"
    "\xE4\xB8\xAD\xE6\x96\x87\xE8\xBE\x93\xE5\x85\xA5\xE6\xB3\x95\xE6\xB5\x8B\xE8\xAF\x95\xE3\x80\x82"
    "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xE3\x81\xAE\xE5\x85\xA5\xE5\x8A\x9B\xE3\x80\x82"
    "\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4 \xEC\x9E\x85\xEB\xA0\xA5.\n"
    "Emoji: \xF0\x9F\x98\x80 \xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD\n";

constexpr float kToolbarHeight = 44.0f;
constexpr float kMargin = 16.0f;
const mv_rect kClearButton{12.0f, 8.0f, 88.0f, 28.0f};

bool contains(const mv_rect &r, mv_point p) {
    return p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height;
}

struct TextColor {
    mv_canvas *canvas;
    mv_color color;
};

void draw_glyph_batch(const mv_image_view *atlas, const mv_image_quad *quads, size_t count, void *userdata) {
    const auto *tc = static_cast<const TextColor *>(userdata);
    mv_canvas_draw_image_quads(tc->canvas, atlas, quads, count, tc->color);
}

void draw_text(mv_canvas *canvas, const mv_text_layout *layout, mv_point at, float scale, mv_color color,
               const mv_rect *clip = nullptr) {
    TextColor tc{canvas, color};
    mv_text_layout_draw(layout, at, scale, clip, draw_glyph_batch, &tc);
}

// ---- custom window chrome ----------------------------------------------------
//
// The window is borderless (MV_WINDOW_BORDERLESS) and the app draws its own
// title bar in one of three styles; miyov-window does the platform part:
// drag and double-click on the title bar, the 8 resize edges, DWM rounded
// corners and shadow, snap layouts on the Windows 11 maximize button, and
// the caption button actions (mv_hit_region). Phase 3's Layer 2 chrome
// presets will draw this for you; until then this is the reference.

enum class ChromeStyle { Native, Win11, Linux, MacOS };

// Caption button glyphs (close, minimize, maximize, restore) rendered at the
// window's DPI as an A8 strip, drawn like text with mv_canvas_draw_image_quads.
class IconStrip {
  public:
    enum Icon { Close = 0, Minimize = 1, Maximize = 2, Restore = 3 };

    void build(float scale, float logical_size) {
        if (scale == built_scale_ && logical_size == built_size_) {
            return;
        }
        built_scale_ = scale;
        built_size_ = logical_size;
        const float s = logical_size * scale;          // icon box, physical
        cell_ = static_cast<int32_t>(std::ceil(s)) + 2; // + 1 px of anti-aliasing each side
        const float hw = 0.5f * std::max(1.0f, scale);  // half the stroke width
        pixels_.assign(static_cast<size_t>(cell_) * 4U * static_cast<size_t>(cell_), 0);
        const float o = (static_cast<float>(cell_) - s) * 0.5f;
        for (int icon = 0; icon < 4; ++icon) {
            std::vector<Seg> segs;
            const float a = o + hw;      // stroke centers stay inside the box
            const float b = o + s - hw;
            switch (icon) {
            case Close:
                segs = {{a, a, b, b}, {b, a, a, b}};
                break;
            case Minimize:
                segs = {{a, o + s * 0.5f, b, o + s * 0.5f}};
                break;
            case Maximize:
                segs = {{a, a, b, a}, {b, a, b, b}, {b, b, a, b}, {a, b, a, a}};
                break;
            default: { // restore: a front window and the edge of one behind it
                const float d = s * 0.22f;
                segs = {{a, a + d, b - d, a + d}, {b - d, a + d, b - d, b}, {b - d, b, a, b}, {a, b, a, a + d},
                        {a + d, a, b, a},         {b, a, b, b - d},         {a + d, a, a + d, a + d},
                        {b - d, b - d, b, b - d}};
                break;
            }
            }
            for (int32_t y = 0; y < cell_; ++y) {
                for (int32_t x = 0; x < cell_; ++x) {
                    const float px = static_cast<float>(x) + 0.5f;
                    const float py = static_cast<float>(y) + 0.5f;
                    float d = 1e9f;
                    for (const Seg &g : segs) {
                        d = std::min(d, distance(g, px, py));
                    }
                    const float cover = std::clamp(hw + 0.5f - d, 0.0f, 1.0f);
                    pixels_[static_cast<size_t>(y) * static_cast<size_t>(cell_) * 4U +
                            static_cast<size_t>(icon * cell_ + x)] = static_cast<uint8_t>(std::lround(cover * 255.0f));
                }
            }
        }
        view_ = mv_image_view{};
        view_.struct_size = sizeof(view_);
        view_.format = MV_PIXEL_A8;
        view_.width = cell_ * 4;
        view_.height = cell_;
        view_.stride = cell_ * 4;
        view_.pixels = pixels_.data();
        view_.id = next_id(); // a new image whenever the size changes
        view_.version = 1;
        view_.dirty_base_version = 0;
        view_.dirty = mv_irect{0, 0, view_.width, view_.height};
    }

    // Draw `icon` centered on a logical point.
    void draw(mv_canvas *canvas, Icon icon, mv_point center, float scale, mv_color color) const {
        if (cell_ == 0) {
            return;
        }
        mv_image_quad q{};
        q.dst_x = static_cast<int32_t>(std::lround(center.x * scale)) - cell_ / 2;
        q.dst_y = static_cast<int32_t>(std::lround(center.y * scale)) - cell_ / 2;
        q.src_x = static_cast<int32_t>(icon) * cell_;
        q.src_y = 0;
        q.width = cell_;
        q.height = cell_;
        mv_canvas_draw_image_quads(canvas, &view_, &q, 1, color);
    }

  private:
    struct Seg {
        float x0, y0, x1, y1;
    };
    static float distance(const Seg &g, float px, float py) {
        const float dx = g.x1 - g.x0;
        const float dy = g.y1 - g.y0;
        const float len2 = dx * dx + dy * dy;
        const float t = len2 > 0.0f ? std::clamp(((px - g.x0) * dx + (py - g.y0) * dy) / len2, 0.0f, 1.0f) : 0.0f;
        const float ex = g.x0 + t * dx - px;
        const float ey = g.y0 + t * dy - py;
        return std::sqrt(ex * ex + ey * ey);
    }
    static uint64_t next_id() {
        static uint64_t counter = 0x1C0A000000000000ULL; // apart from the glyph atlas ids
        return ++counter;
    }

    std::vector<uint8_t> pixels_;
    mv_image_view view_{};
    int32_t cell_ = 0;
    float built_scale_ = 0.0f;
    float built_size_ = 0.0f;
};

struct Chrome {
    ChromeStyle style = ChromeStyle::Native;
    float height = 0.0f; // logical title bar height, 0 with the OS frame
    bool maximized = false;
    int hovered = -1; // index into buttons
    mv_text_layout *title = nullptr;
    IconStrip icons;

    struct Button {
        mv_rect hit;      // hit-test area (logical)
        uint32_t region;  // MV_HIT_MINIMIZE / MAXIMIZE / CLOSE
        mv_a11y_node *a11y = nullptr;
    };
    Button buttons[3]{}; // minimize, maximize, close
    int button_count = 0;

    static const char *name(ChromeStyle st) {
        switch (st) {
        case ChromeStyle::Win11: return "win11";
        case ChromeStyle::Linux: return "linux";
        case ChromeStyle::MacOS: return "macos";
        default: return "native";
        }
    }

    void set_style(ChromeStyle st) {
        style = st;
        height = st == ChromeStyle::Native ? 0.0f : st == ChromeStyle::Linux ? 46.0f : 32.0f;
        button_count = st == ChromeStyle::Native ? 0 : 3;
        buttons[0].region = MV_HIT_MINIMIZE;
        buttons[1].region = MV_HIT_MAXIMIZE;
        buttons[2].region = MV_HIT_CLOSE;
    }

    // Lay the caption buttons out for a window `width` logical pixels wide.
    void layout(float width) {
        for (int i = 0; i < button_count; ++i) {
            mv_rect &r = buttons[i].hit;
            switch (style) {
            case ChromeStyle::Win11: // 46 x 32 rectangles at the top right
                r = mv_rect{width - 46.0f * static_cast<float>(3 - i), 0.0f, 46.0f, height};
                break;
            case ChromeStyle::Linux: { // 24 px circles at the right of the header bar
                const float cx = width - 23.0f - 34.0f * static_cast<float>(2 - i);
                r = mv_rect{cx - 15.0f, height * 0.5f - 15.0f, 30.0f, 30.0f};
                break;
            }
            case ChromeStyle::MacOS: { // traffic lights at the top left: close, minimize, zoom
                static const int order[3] = {1, 2, 0}; // minimize, maximize, close -> slot
                const float cx = 20.0f + 20.0f * static_cast<float>(order[i]);
                r = mv_rect{cx - 8.0f, height * 0.5f - 8.0f, 16.0f, 16.0f};
                break;
            }
            default:
                break;
            }
        }
    }

    mv_rect bar(float width) const { return mv_rect{0.0f, 0.0f, width, height}; }

    uint32_t hit_test(mv_point p) const {
        for (int i = 0; i < button_count; ++i) {
            if (contains(buttons[i].hit, p)) {
                return buttons[i].region;
            }
        }
        return MV_HIT_CLIENT;
    }

    // Returns true if the hovered button changed (repaint the bar).
    bool hover(mv_point p) {
        int now = -1;
        for (int i = 0; i < button_count; ++i) {
            if (contains(buttons[i].hit, p)) {
                now = i;
            }
        }
        if (now == hovered) {
            return false;
        }
        hovered = now;
        return true;
    }

    void paint(mv_canvas *canvas, float width, float scale, bool active) {
        if (style == ChromeStyle::Native) {
            return;
        }
        const mv_color bg = style == ChromeStyle::Linux ? mv_color{0.92f, 0.92f, 0.93f, 1.0f}
                                                         : mv_color{0.95f, 0.95f, 0.96f, 1.0f};
        const mv_rect b = bar(width);
        mv_canvas_fill_rect(canvas, &b, bg);
        const mv_color ink = active ? mv_color{0.12f, 0.12f, 0.14f, 1.0f} : mv_color{0.55f, 0.55f, 0.58f, 1.0f};
        icons.build(scale, style == ChromeStyle::Linux ? 8.0f : 10.0f);
        for (int i = 0; i < button_count; ++i) {
            const mv_rect &r = buttons[i].hit;
            const mv_point c{r.x + r.width * 0.5f, r.y + r.height * 0.5f};
            const IconStrip::Icon icon = i == 0   ? IconStrip::Minimize
                                         : i == 2 ? IconStrip::Close
                                         : maximized ? IconStrip::Restore
                                                     : IconStrip::Maximize;
            const bool hot = hovered == i;
            if (style == ChromeStyle::Win11) {
                if (hot) {
                    const mv_color fill = i == 2 ? mv_color{0.77f, 0.17f, 0.11f, 1.0f} : mv_color{0.88f, 0.88f, 0.9f, 1.0f};
                    mv_canvas_fill_rect(canvas, &r, fill);
                }
                icons.draw(canvas, icon, c, scale, hot && i == 2 ? mv_color{1.0f, 1.0f, 1.0f, 1.0f} : ink);
            } else if (style == ChromeStyle::Linux) {
                const mv_rect circle{c.x - 12.0f, c.y - 12.0f, 24.0f, 24.0f};
                const mv_corner_radii round{12.0f, 12.0f, 12.0f, 12.0f};
                mv_canvas_fill_rounded_rect(canvas, &circle, &round,
                                            hot ? mv_color{0.80f, 0.80f, 0.82f, 1.0f} : mv_color{0.86f, 0.86f, 0.87f, 1.0f});
                icons.draw(canvas, icon, c, scale, ink);
            } else { // macOS traffic lights; symbols appear on hover
                static const mv_color lights[3] = {{0.996f, 0.737f, 0.180f, 1.0f},  // minimize: yellow
                                                   {0.157f, 0.784f, 0.251f, 1.0f},  // zoom: green
                                                   {1.0f, 0.373f, 0.341f, 1.0f}};   // close: red
                const mv_rect circle{c.x - 6.0f, c.y - 6.0f, 12.0f, 12.0f};
                const mv_corner_radii round{6.0f, 6.0f, 6.0f, 6.0f};
                mv_canvas_fill_rounded_rect(canvas, &circle, &round,
                                            active || hovered >= 0 ? lights[i] : mv_color{0.82f, 0.82f, 0.83f, 1.0f});
            }
        }
        if (title != nullptr) {
            mv_text_metrics m{};
            mv_text_layout_get_metrics(title, &m);
            float x = style == ChromeStyle::Win11 ? 14.0f : (width - m.width) * 0.5f;
            if (style == ChromeStyle::MacOS) {
                x = std::max(x, 80.0f);
            }
            const mv_rect clip{0.0f, 0.0f, button_count > 0 && style != ChromeStyle::MacOS ? buttons[0].hit.x - 8.0f : width,
                               height};
            draw_text(canvas, title, mv_point{x, (height - m.height) * 0.5f}, scale, ink, &clip);
        }
        const mv_rect line{0.0f, height - 1.0f, width, 1.0f};
        mv_canvas_fill_rect(canvas, &line, mv_color{0.84f, 0.84f, 0.86f, 1.0f});
    }

    void build_a11y(mv_a11y_node *root) {
        static const char *labels[3] = {"Minimize", "Maximize", "Close"};
        for (int i = 0; i < button_count; ++i) {
            mv_a11y_node_add_child(root, MV_A11Y_ROLE_BUTTON, &buttons[i].a11y);
            mv_a11y_node_set_label(buttons[i].a11y, labels[i]);
            mv_a11y_node_add_action(buttons[i].a11y, MV_A11Y_ACTION_CLICK);
        }
    }

    void update_a11y() {
        for (int i = 0; i < button_count; ++i) {
            if (buttons[i].a11y != nullptr) {
                mv_a11y_node_set_bounds(buttons[i].a11y, &buttons[i].hit);
                if (i == 1) {
                    mv_a11y_node_set_label(buttons[i].a11y, maximized ? "Restore" : "Maximize");
                }
            }
        }
    }
};

struct Editor {
    mv_window *window = nullptr;
    mv_canvas *canvas = nullptr;
    mv_text_context *text = nullptr;
    mv_font *font = nullptr;
    mv_font *ui_font = nullptr;
    mv_text_layout *layout = nullptr;       // document (with any preedit spliced in)
    mv_text_layout *button_label = nullptr; // "Clear"
    mv_a11y_tree *a11y = nullptr;
    mv_a11y_node *a11y_editor = nullptr;
    mv_a11y_node *a11y_clear = nullptr;
    std::atomic<bool> clear_requested{false};
    std::atomic<uint32_t> caption_action{0}; // MV_HIT_* from a screen reader
    // Selection a screen reader asked for (run << 32 | character), applied
    // on the UI thread.
    std::atomic<bool> a11y_select_requested{false};
    std::atomic<uint64_t> a11y_select_anchor{0};
    std::atomic<uint64_t> a11y_select_focus{0};
    Chrome chrome;

    // The document as published to screen readers: one text run per
    // visual line (split every 255 characters), each with the byte offset
    // where every character starts plus the run's end.
    struct A11yRun {
        std::vector<size_t> chars;
    };
    std::vector<A11yRun> a11y_runs;
    uint64_t layout_generation = 0;
    uint64_t a11y_runs_generation = ~0ULL;
    float a11y_runs_scroll = -1.0f;
    float a11y_runs_top = -1.0f;

    std::string doc;
    size_t caret = 0;
    size_t anchor = 0;
    std::string preedit; // IME composition, shown at the caret
    int32_t preedit_cursor = -1;
    float scroll = 0.0f;
    float width = 900.0f;
    float height = 600.0f;
    float scale = 1.0f;
    bool dragging = false;
    bool focused = false;
    int frames = 0;
    int max_frames = 0;
    bool close = false;

    float top() const { return chrome.height + kToolbarHeight; } // first document pixel
    mv_rect clear_button() const {
        return mv_rect{kClearButton.x, chrome.height + kClearButton.y, kClearButton.width, kClearButton.height};
    }

    // ---- text ---------------------------------------------------------------

    void relayout() {
        mv_text_layout_destroy(layout);
        layout = nullptr;
        std::string shown = doc;
        shown.insert(caret, preedit);
        mv_text_layout_desc d{};
        d.struct_size = sizeof(d);
        d.utf8 = shown.data();
        d.utf8_length = shown.size();
        d.font = font;
        d.max_width = std::max(50.0f, width - 2.0f * kMargin);
        mv_text_layout_create(text, &d, &layout);
        ++layout_generation;
        update_ime_rect();
        update_a11y();
        mv_window_invalidate_rect(window, nullptr);
    }

    // Caret position in the shown text (the preedit sits at `caret`).
    size_t shown_caret() const {
        if (preedit.empty()) {
            return caret;
        }
        return caret + static_cast<size_t>(preedit_cursor >= 0 ? preedit_cursor : static_cast<int32_t>(preedit.size()));
    }

    mv_rect caret_rect() const {
        mv_rect r{0.0f, 0.0f, 0.0f, 0.0f};
        if (layout != nullptr) {
            mv_text_layout_caret_rect(layout, shown_caret(), &r);
        }
        r.x += kMargin;
        r.y += top() + kMargin - scroll;
        return r;
    }

    void update_ime_rect() {
        const mv_rect r = caret_rect();
        mv_window_set_text_input_rect(window, &r);
    }

    void keep_caret_visible() {
        const mv_rect r = caret_rect();
        const float t = top();
        if (r.y < t) {
            scroll -= t - r.y;
        } else if (r.y + r.height > height) {
            scroll += r.y + r.height - height;
        }
        clamp_scroll();
    }

    void clamp_scroll() {
        mv_text_metrics m{};
        if (layout != nullptr) {
            mv_text_layout_get_metrics(layout, &m);
        }
        const float max_scroll = std::max(0.0f, m.height + 2.0f * kMargin - (height - top()));
        scroll = std::clamp(scroll, 0.0f, max_scroll);
    }

    void replace_selection(const std::string &with) {
        const size_t a = std::min(caret, anchor);
        const size_t b = std::max(caret, anchor);
        doc.replace(a, b - a, with);
        caret = anchor = a + with.size();
        relayout();
        keep_caret_visible();
    }

    void move(uint32_t motion, bool extend) {
        if (layout == nullptr || !preedit.empty()) {
            return;
        }
        if (!extend && caret != anchor &&
            (motion == MV_CARET_VISUAL_LEFT || motion == MV_CARET_VISUAL_RIGHT)) {
            caret = anchor = motion == MV_CARET_VISUAL_LEFT ? std::min(caret, anchor) : std::max(caret, anchor);
        } else {
            size_t out = caret;
            mv_text_layout_move_caret(layout, caret, motion, &out);
            caret = out;
            if (!extend) {
                anchor = caret;
            }
        }
        update_ime_rect();
        keep_caret_visible();
        update_a11y();
        mv_window_invalidate_rect(window, nullptr);
    }

    size_t hit(mv_point p) const {
        size_t out = 0;
        if (layout != nullptr) {
            mv_text_layout_hit_test(layout, mv_point{p.x - kMargin, p.y - top() - kMargin + scroll}, &out);
        }
        return std::min(out, doc.size());
    }

    // ---- accessibility ------------------------------------------------------

    void build_a11y() {
        mv_a11y_tree_create(&a11y);
        mv_a11y_node *root = mv_a11y_tree_root(a11y);
        mv_a11y_node_set_label(root, "MiyovUI text editor");
        mv_a11y_node_add_child(root, MV_A11Y_ROLE_BUTTON, &a11y_clear);
        mv_a11y_node_set_label(a11y_clear, "Clear");
        mv_a11y_node_set_description(a11y_clear, "Delete all text");
        mv_a11y_node_set_state(a11y_clear, MV_A11Y_STATE_FOCUSABLE);
        mv_a11y_node_add_action(a11y_clear, MV_A11Y_ACTION_CLICK);
        mv_a11y_node_add_child(root, MV_A11Y_ROLE_MULTILINE_TEXT_INPUT, &a11y_editor);
        mv_a11y_node_set_label(a11y_editor, "Document");
        mv_a11y_node_set_state(a11y_editor, MV_A11Y_STATE_FOCUSABLE);
        mv_a11y_node_add_action(a11y_editor, MV_A11Y_ACTION_FOCUS);
        mv_a11y_node_add_action(a11y_editor, MV_A11Y_ACTION_SET_TEXT_SELECTION);
        chrome.build_a11y(root);
        mv_a11y_tree_set_focus(a11y, mv_a11y_node_get_id(a11y_editor));
        mv_a11y_tree_set_action_handler(a11y, on_a11y_action, this);
    }

    // May run on AccessKit's thread: only flag it and wake the loop.
    static void on_a11y_action(const mv_a11y_action_request *request, void *userdata) {
        auto *self = static_cast<Editor *>(userdata);
        if (request->action == MV_A11Y_ACTION_SET_TEXT_SELECTION &&
            request->target == mv_a11y_node_get_id(self->a11y_editor)) {
            const auto pack = [](const mv_a11y_text_position &p) {
                return (static_cast<uint64_t>(p.run) << 32U) | p.character;
            };
            self->a11y_select_anchor.store(pack(request->anchor));
            self->a11y_select_focus.store(pack(request->focus));
            self->a11y_select_requested.store(true);
            mv_wake_event_loop();
            return;
        }
        if (request->action != MV_A11Y_ACTION_CLICK) {
            return;
        }
        if (request->target == mv_a11y_node_get_id(self->a11y_clear)) {
            self->clear_requested.store(true);
            mv_wake_event_loop();
        }
        for (int i = 0; i < self->chrome.button_count; ++i) {
            if (self->chrome.buttons[i].a11y != nullptr &&
                request->target == mv_a11y_node_get_id(self->chrome.buttons[i].a11y)) {
                self->caption_action.store(self->chrome.buttons[i].region);
                mv_wake_event_loop();
            }
        }
    }

    // Linux: AT-SPI reports positions relative to the window's place on
    // screen (X11; unknown on Wayland, where they stay window-relative).
    void update_a11y_window_bounds() {
#if defined(__linux__)
        mv_irect client{};
        mv_irect frame{};
        if (a11y != nullptr && mv_window_get_screen_bounds(window, &client, &frame) == MV_OK) {
            const auto to_rect = [](const mv_irect &r) {
                return mv_rect{static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.width),
                               static_cast<float>(r.height)};
            };
            const mv_rect outer = to_rect(frame);
            const mv_rect inner = to_rect(client);
            mv_a11y_tree_set_window_bounds(a11y, &outer, &inner);
        }
#endif
    }

    void update_a11y() {
        if (a11y == nullptr) {
            return;
        }
        const mv_rect editor{0.0f, top(), width, std::max(0.0f, height - top())};
        mv_a11y_node_set_bounds(a11y_editor, &editor);
        const mv_rect clear = clear_button();
        mv_a11y_node_set_bounds(a11y_clear, &clear);
        chrome.update_a11y();
        mv_a11y_node_set_value(a11y_editor, doc.c_str());
    }

    // Character boxes of [g0, g1) in window coordinates (several where bidi
    // splits a cluster; the union is enough here).
    bool char_box(size_t g0, size_t g1, mv_rect &out) const {
        mv_rect rects[4];
        size_t n = 0;
        const mv_result r = mv_text_layout_selection_rects(layout, g0, g1, rects, 4, &n);
        if ((r != MV_OK && r != MV_ERROR_LIMIT_REACHED) || n == 0) {
            return false;
        }
        n = std::min<size_t>(n, 4);
        float x0 = rects[0].x;
        float x1 = rects[0].x + rects[0].width;
        for (size_t i = 1; i < n; ++i) {
            x0 = std::min(x0, rects[i].x);
            x1 = std::max(x1, rects[i].x + rects[i].width);
        }
        out = mv_rect{x0 + kMargin, rects[0].y + top() + kMargin - scroll, x1 - x0, rects[0].height};
        return true;
    }

    // Rebuilds the text runs from the layout: what Narrator reads by
    // character, word and line, and what UI Automation's TextPattern and
    // AT-SPI's Text interface return.
    void build_text_runs() {
        std::vector<mv_text_line> lines;
        for (uint32_t i = 0;; ++i) {
            mv_text_line l{};
            if (mv_text_layout_get_line(layout, i, &l) != MV_OK) {
                break;
            }
            lines.push_back(l);
        }
        if (lines.empty()) {
            mv_text_line l{};
            l.height = 20.0f;
            lines.push_back(l);
        }
        struct Built {
            mv_a11y_text_run run{};
            std::vector<uint8_t> lengths;
            std::vector<float> positions;
            std::vector<float> widths;
            std::vector<uint8_t> words;
        };
        std::vector<Built> built;
        a11y_runs.clear();
        const float oy = top() + kMargin - scroll;
        for (size_t li = 0; li < lines.size(); ++li) {
            const mv_text_line &line = lines[li];
            const size_t begin = li == 0 ? 0 : std::min(line.byte_start, doc.size());
            const size_t end = li + 1 < lines.size() ? std::min(lines[li + 1].byte_start, doc.size()) : doc.size();
            const bool rtl = line.direction == MV_TEXT_DIRECTION_RTL;
            // Characters: grapheme clusters, cut at code points if one is
            // longer than 255 bytes (AccessKit stores lengths as bytes).
            std::vector<size_t> starts;
            for (size_t g = begin; g < end;) {
                const size_t next = std::min(std::max(mv_utf8_next_grapheme(doc.data(), doc.size(), g), g + 1), end);
                for (size_t c = g; c < next;) {
                    starts.push_back(c);
                    size_t stop = std::min(next, c + 255);
                    while (stop < next && (static_cast<unsigned char>(doc[stop]) & 0xC0U) == 0x80U) {
                        --stop;
                    }
                    c = stop;
                }
                g = next;
            }
            // Runs of at most 255 characters (word starts are bytes too).
            size_t k = 0;
            do {
                const size_t count = std::min<size_t>(starts.size() - k, 255);
                A11yRun map;
                Built b;
                std::vector<mv_rect> boxes;
                float x0 = 0.0f;
                float x1 = 0.0f;
                bool any = false;
                for (size_t c = k; c < k + count; ++c) {
                    const size_t c0 = starts[c];
                    const size_t c1 = c + 1 < starts.size() ? starts[c + 1] : end;
                    mv_rect box{};
                    if (doc[c0] == '\n' || !char_box(c0, c1, box)) {
                        const float edge = kMargin + (rtl ? line.x : line.x + line.width);
                        box = mv_rect{edge, line.y + oy, 0.0f, line.height};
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
                    const unsigned char first = static_cast<unsigned char>(doc[c0]);
                    const bool space = first == ' ' || first == '\t' || first == '\n';
                    const bool prev_space = c == k || doc[starts[c - 1]] == ' ' || doc[starts[c - 1]] == '\t';
                    if (!space && prev_space) {
                        b.words.push_back(static_cast<uint8_t>(c - k));
                    }
                }
                if (!any) {
                    x0 = kMargin + line.x;
                    x1 = x0 + line.width;
                }
                map.chars.push_back(k + count < starts.size() ? starts[k + count] : end);
                for (const mv_rect &box : boxes) {
                    b.positions.push_back(rtl ? x1 - (box.x + box.width) : box.x - x0);
                    b.widths.push_back(box.width);
                }
                const size_t run_begin = count > 0 ? starts[k] : begin;
                b.run.struct_size = sizeof(mv_a11y_text_run);
                b.run.direction = rtl ? MV_A11Y_TEXT_RTL : MV_A11Y_TEXT_LTR;
                b.run.text_length = map.chars.back() - run_begin;
                b.run.bounds = mv_rect{x0, line.y + oy, x1 - x0, line.height};
                b.run.char_count = static_cast<uint32_t>(count);
                b.run.word_count = static_cast<uint32_t>(b.words.size());
                if (count == 0) {
                    map.chars.front() = run_begin;
                }
                a11y_runs.push_back(std::move(map));
                built.push_back(std::move(b));
                k += count;
            } while (k < starts.size());
        }
        std::vector<mv_a11y_text_run> runs;
        runs.reserve(built.size());
        for (size_t i = 0; i < built.size(); ++i) {
            Built &b = built[i];
            const size_t run_begin = a11y_runs[i].chars.front();
            b.run.text_utf8 = doc.data() + run_begin;
            b.run.char_lengths = b.lengths.data();
            b.run.char_positions = b.positions.data();
            b.run.char_widths = b.widths.data();
            b.run.word_starts = b.words.empty() ? nullptr : b.words.data();
            runs.push_back(b.run);
        }
        mv_a11y_node_set_text_runs(a11y_editor, runs.data(), static_cast<uint32_t>(runs.size()));
    }

    // Byte offset in doc -> (run, character). An offset where one run ends
    // and the next begins belongs to the next run.
    mv_a11y_text_position position_of(size_t offset) const {
        mv_a11y_text_position p{0, 0};
        for (size_t i = 0; i < a11y_runs.size(); ++i) {
            const std::vector<size_t> &c = a11y_runs[i].chars;
            if (offset < c.front()) {
                break;
            }
            p.run = static_cast<uint32_t>(i);
            const auto it = std::upper_bound(c.begin(), c.end(), offset);
            p.character = static_cast<uint32_t>(std::max<std::ptrdiff_t>(0, (it - c.begin()) - 1));
        }
        return p;
    }

    bool offset_of(uint64_t packed, size_t &out) const {
        const auto run = static_cast<size_t>(packed >> 32U);
        const auto character = static_cast<size_t>(packed & 0xFFFFFFFFULL);
        if (run >= a11y_runs.size() || character >= a11y_runs[run].chars.size()) {
            return false;
        }
        out = a11y_runs[run].chars[character];
        return true;
    }

    // Once per loop iteration, before publishing: text runs when the layout
    // or its position changed, and the caret or selection.
    void sync_a11y_text() {
        if (a11y == nullptr || layout == nullptr || !preedit.empty()) {
            return; // while composing the layout holds the preedit too
        }
        if (a11y_runs_generation != layout_generation || a11y_runs_scroll != scroll || a11y_runs_top != top()) {
            build_text_runs();
            a11y_runs_generation = layout_generation;
            a11y_runs_scroll = scroll;
            a11y_runs_top = top();
        }
        mv_a11y_node_set_text_selection(a11y_editor, position_of(anchor), position_of(caret));
    }

    // A screen reader moved the caret or selected text (UI Automation
    // ITextRangeProvider::Select, AT-SPI SetCaretOffset / SetSelection).
    void apply_a11y_selection() {
        size_t a = 0;
        size_t f = 0;
        if (!preedit.empty() || !offset_of(a11y_select_anchor.load(), a) || !offset_of(a11y_select_focus.load(), f)) {
            return;
        }
        anchor = std::min(a, doc.size());
        caret = std::min(f, doc.size());
        update_ime_rect();
        keep_caret_visible();
        mv_window_invalidate_rect(window, nullptr);
    }

    // ---- chrome -------------------------------------------------------------

    void layout_chrome() {
        chrome.layout(width);
        if (chrome.style != ChromeStyle::Native) {
            const mv_rect bar = chrome.bar(width);
            mv_window_set_drag_regions(window, &bar, 1); // drag, double-click to maximize
        }
    }

    void invalidate_chrome() {
        const mv_rect bar = chrome.bar(width);
        mv_window_invalidate_rect(window, &bar);
    }

    // Caption buttons first, then miyov-window's resize edges and drag region.
    static uint32_t hit_test(mv_window *window, mv_point p, void *userdata) {
        const auto &self = *static_cast<const Editor *>(userdata);
        const uint32_t button = self.chrome.hit_test(p);
        return button != MV_HIT_CLIENT ? button : mv_window_default_hit_test(window, p);
    }

    // ---- painting -----------------------------------------------------------

    void paint(const mv_irect &damage) {
        if (mv_canvas_begin_frame(canvas, &damage) != MV_OK) {
            return;
        }
        mv_canvas_clear(canvas, mv_color{1.0f, 1.0f, 1.0f, 1.0f});
        chrome.paint(canvas, width, scale, focused);
        const mv_rect toolbar{0.0f, chrome.height, width, kToolbarHeight};
        mv_canvas_fill_rect(canvas, &toolbar, mv_color{0.94f, 0.94f, 0.96f, 1.0f});
        const mv_corner_radii round{6.0f, 6.0f, 6.0f, 6.0f};
        const mv_rect clear = clear_button();
        mv_canvas_fill_rounded_rect(canvas, &clear, &round, mv_color{0.85f, 0.87f, 0.92f, 1.0f});
        if (button_label != nullptr) {
            mv_text_metrics m{};
            mv_text_layout_get_metrics(button_label, &m);
            const mv_point at{clear.x + (clear.width - m.width) * 0.5f, clear.y + (clear.height - m.height) * 0.5f};
            draw_text(canvas, button_label, at, scale, mv_color{0.08f, 0.08f, 0.1f, 1.0f});
        }

        const mv_rect view{0.0f, top(), width, std::max(0.0f, height - top())};
        mv_canvas_push_clip(canvas, &view);
        const mv_point origin{kMargin, top() + kMargin - scroll};
        if (layout != nullptr) {
            // Selection (in document offsets; no preedit while selecting).
            if (caret != anchor && preedit.empty()) {
                std::vector<mv_rect> rects(16);
                size_t n = 0;
                if (mv_text_layout_selection_rects(layout, anchor, caret, rects.data(), rects.size(), &n) ==
                    MV_ERROR_LIMIT_REACHED) {
                    rects.resize(n);
                    mv_text_layout_selection_rects(layout, anchor, caret, rects.data(), rects.size(), &n);
                }
                for (size_t i = 0; i < std::min(n, rects.size()); ++i) {
                    mv_rect r = rects[i];
                    r.x += origin.x;
                    r.y += origin.y;
                    mv_canvas_fill_rect(canvas, &r,
                                        focused ? mv_color{0.65f, 0.78f, 1.0f, 1.0f} : mv_color{0.85f, 0.85f, 0.88f, 1.0f});
                }
            }
            draw_text(canvas, layout, origin, scale, mv_color{0.08f, 0.08f, 0.1f, 1.0f}, &view);
            // Preedit underline: one rect per line piece of the composition.
            if (!preedit.empty()) {
                mv_rect rects[16];
                size_t n = 0;
                mv_text_layout_selection_rects(layout, caret, caret + preedit.size(), rects, 16, &n);
                for (size_t i = 0; i < std::min<size_t>(n, 16); ++i) {
                    const mv_rect u{rects[i].x + origin.x, rects[i].y + origin.y + rects[i].height - 2.0f,
                                    rects[i].width, 1.5f};
                    mv_canvas_fill_rect(canvas, &u, mv_color{0.2f, 0.3f, 0.8f, 1.0f});
                }
            }
            if (focused) {
                mv_rect c = caret_rect();
                c.width = 1.5f;
                mv_canvas_fill_rect(canvas, &c, mv_color{0.0f, 0.0f, 0.0f, 1.0f});
            }
        }
        mv_canvas_pop_clip(canvas);
        mv_canvas_end_frame(canvas);
        ++frames;
        if (max_frames > 0) { // smoke test: keep painting until N frames
            if (frames >= max_frames) {
                close = true;
            } else {
                mv_window_invalidate_rect(window, nullptr);
            }
        }
    }

    // ---- input --------------------------------------------------------------

    void on_key(const mv_event_key &k) {
        if (!k.pressed) {
            return;
        }
        const bool shift = (k.modifiers & MV_MOD_SHIFT) != 0U;
        const bool ctrl = (k.modifiers & (MV_MOD_CTRL | MV_MOD_SUPER)) != 0U;
        if (!preedit.empty()) {
            return; // the IME owns the keys while composing
        }
        switch (k.keycode) {
        case MV_KEY_LEFT: move(ctrl ? MV_CARET_PREV_WORD : MV_CARET_VISUAL_LEFT, shift); break;
        case MV_KEY_RIGHT: move(ctrl ? MV_CARET_NEXT_WORD : MV_CARET_VISUAL_RIGHT, shift); break;
        case MV_KEY_UP: move(MV_CARET_LINE_UP, shift); break;
        case MV_KEY_DOWN: move(MV_CARET_LINE_DOWN, shift); break;
        case MV_KEY_HOME: move(MV_CARET_LINE_START, shift); break;
        case MV_KEY_END: move(MV_CARET_LINE_END, shift); break;
        case MV_KEY_ENTER: replace_selection("\n"); break;
        case MV_KEY_TAB: replace_selection("    "); break;
        case MV_KEY_BACKSPACE:
            if (caret == anchor && caret > 0) {
                anchor = mv_utf8_prev_grapheme(doc.data(), doc.size(), caret);
            }
            replace_selection("");
            break;
        case MV_KEY_DELETE:
            if (caret == anchor && caret < doc.size()) {
                anchor = mv_utf8_next_grapheme(doc.data(), doc.size(), caret);
            }
            replace_selection("");
            break;
        case MV_KEY_A:
            if (ctrl) {
                anchor = 0;
                caret = doc.size();
                update_a11y();
                mv_window_invalidate_rect(window, nullptr);
            }
            break;
        default: break;
        }
    }

    void on_composition() {
        char buf[256];
        int32_t cursor = -1;
        const size_t n = mv_window_get_ime_composition(window, buf, sizeof(buf), &cursor);
        if (n > 0 && caret != anchor) {
            replace_selection(""); // composing replaces the selection
        }
        preedit.assign(buf, std::min(n, sizeof(buf) - 1));
        preedit_cursor = cursor;
        relayout();
        keep_caret_visible();
    }

    static bool on_event(const mv_event *ev, void *userdata) {
        auto &e = *static_cast<Editor *>(userdata);
        switch (ev->type) {
        case MV_EVENT_CLOSE_REQUESTED: e.close = true; break;
        case MV_EVENT_RESIZE: {
            mv_surface_desc surface{};
            surface.struct_size = sizeof(surface);
            mv_window_get_surface(e.window, &surface);
            mv_canvas_resize(e.canvas, &surface);
            e.width = static_cast<float>(ev->data.resize.width);
            e.height = static_cast<float>(ev->data.resize.height);
            e.layout_chrome();
            e.relayout();
            e.clamp_scroll();
            break;
        }
        case MV_EVENT_DPI_CHANGED:
            e.scale = mv_window_get_dpi_scale(e.window);
            mv_a11y_tree_set_scale(e.a11y, e.scale);
            mv_window_invalidate_rect(e.window, nullptr);
            break;
        case MV_EVENT_MOVE: e.update_a11y_window_bounds(); break;
        case MV_EVENT_FOCUS:
            e.focused = ev->data.focus.focused;
            mv_a11y_tree_set_window_focused(e.a11y, e.focused);
            mv_window_invalidate_rect(e.window, nullptr);
            break;
        case MV_EVENT_PAINT: e.paint(ev->data.paint.damage); break;
        case MV_EVENT_WINDOW_STATE:
            e.chrome.maximized = ev->data.state.maximized;
            e.update_a11y();
            e.invalidate_chrome();
            break;
        case MV_EVENT_MOUSE_LEAVE:
            if (e.chrome.hovered >= 0) {
                e.chrome.hovered = -1;
                e.invalidate_chrome();
            }
            break;
        case MV_EVENT_TEXT_INPUT:
            e.preedit.clear();
            e.replace_selection(ev->data.text.utf8);
            break;
        case MV_EVENT_IME_COMPOSITION: e.on_composition(); break;
        case MV_EVENT_KEY: e.on_key(ev->data.key); break;
        case MV_EVENT_MOUSE_BUTTON: {
            const mv_event_mouse &m = ev->data.mouse;
            if (m.button != MV_MOUSE_LEFT) {
                break;
            }
            if (m.pressed && contains(e.clear_button(), m.position)) {
                e.clear_requested.store(true);
            } else if (m.pressed && m.position.y > e.top() && e.preedit.empty()) {
                e.caret = e.hit(m.position);
                if ((m.modifiers & MV_MOD_SHIFT) == 0U) {
                    e.anchor = e.caret;
                }
                e.dragging = true;
                e.update_ime_rect();
                mv_window_invalidate_rect(e.window, nullptr);
            } else if (!m.pressed) {
                e.dragging = false;
            }
            break;
        }
        case MV_EVENT_MOUSE_MOVE:
            if (e.chrome.hover(ev->data.mouse.position)) {
                e.invalidate_chrome();
            }
            if (e.dragging) {
                e.caret = e.hit(ev->data.mouse.position);
                e.update_ime_rect();
                mv_window_invalidate_rect(e.window, nullptr);
            }
            break;
        case MV_EVENT_MOUSE_WHEEL:
            e.scroll -= ev->data.wheel.delta_y * 48.0f;
            e.clamp_scroll();
            e.update_ime_rect();
            mv_window_invalidate_rect(e.window, nullptr);
            break;
        default: break;
        }
        return true;
    }

};

std::string read_file(const char *path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

} // namespace

int main(int argc, char **argv) {
    Editor e;
    e.doc = kSample;
    const char *family = "sans-serif";
#if defined(_WIN32)
    ChromeStyle style = ChromeStyle::Win11;
#elif defined(__APPLE__)
    ChromeStyle style = ChromeStyle::MacOS;
#else
    ChromeStyle style = ChromeStyle::Linux;
#endif
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            e.max_frames = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--file") == 0 && i + 1 < argc) {
            e.doc = read_file(argv[++i]);
        } else if (std::strcmp(argv[i], "--font") == 0 && i + 1 < argc) {
            family = argv[++i];
        } else if (std::strcmp(argv[i], "--chrome") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            style = std::strcmp(v, "native") == 0  ? ChromeStyle::Native
                    : std::strcmp(v, "win11") == 0 ? ChromeStyle::Win11
                    : std::strcmp(v, "macos") == 0 ? ChromeStyle::MacOS
                    : std::strcmp(v, "linux") == 0 ? ChromeStyle::Linux
                                                   : style;
        }
    }

    mv_window_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.title = "MiyovUI text editor";
    desc.width = 900;
    desc.height = 600;
    desc.flags = MV_WINDOW_RESIZABLE | MV_WINDOW_HIDDEN; // shown after the a11y attach
    if (style != ChromeStyle::Native) {
        desc.flags |= MV_WINDOW_BORDERLESS | MV_WINDOW_ROUNDED | MV_WINDOW_SHADOW;
    }
    desc.chrome = style == ChromeStyle::Win11   ? MV_CHROME_WIN11
                  : style == ChromeStyle::Linux ? MV_CHROME_LINUX
                  : style == ChromeStyle::MacOS ? MV_CHROME_MACOS
                                                : MV_CHROME_NATIVE;
    mv_result r = mv_window_create(&desc, &e.window);
    if (r != MV_OK) {
        std::fprintf(stderr, "mv_window_create: %s\n", mv_result_string(r));
        return 1;
    }
    // A Wayland compositor may insist on drawing its own frame: then draw
    // no second title bar.
    if (style != ChromeStyle::Native && mv_window_has_system_frame(e.window)) {
        style = ChromeStyle::Native;
    }
    e.chrome.set_style(style);
    e.chrome.maximized = mv_window_is_maximized(e.window);
    std::printf("chrome: %s\n", Chrome::name(style));
    if (style != ChromeStyle::Native) {
        mv_window_set_hit_test_callback(e.window, Editor::hit_test, &e);
    }
    mv_surface_desc canvas_surface{};
    canvas_surface.struct_size = sizeof(canvas_surface);
    mv_window_get_surface(e.window, &canvas_surface);
    mv_canvas_desc cdesc{};
    cdesc.struct_size = sizeof(cdesc);
    cdesc.backend = MV_RENDER_BACKEND_AUTO;
    cdesc.surface = &canvas_surface;
    r = mv_canvas_create(&cdesc, &e.canvas);
    if (r != MV_OK) {
        std::fprintf(stderr, "mv_canvas_create: %s\n", mv_result_string(r));
        mv_window_destroy(e.window);
        return 1;
    }
    e.scale = mv_window_get_dpi_scale(e.window);
    int32_t w = 0;
    int32_t h = 0;
    mv_window_get_size(e.window, &w, &h);
    e.width = static_cast<float>(w);
    e.height = static_cast<float>(h);

    mv_text_context_create(&e.text);
    mv_font_desc fd{};
    fd.struct_size = sizeof(fd);
    fd.family = family;
    fd.size = 17.0f;
    mv_font_create(e.text, &fd, &e.font);
    fd.size = 14.0f;
    fd.weight = MV_FONT_WEIGHT_MEDIUM;
    mv_font_create(e.text, &fd, &e.ui_font);
    mv_text_layout_desc ld{};
    ld.struct_size = sizeof(ld);
    ld.utf8 = "Clear";
    ld.utf8_length = 5;
    ld.font = e.ui_font;
    mv_text_layout_create(e.text, &ld, &e.button_label);
    ld.utf8 = desc.title;
    ld.utf8_length = std::strlen(desc.title);
    mv_text_layout_create(e.text, &ld, &e.chrome.title);
    e.layout_chrome();

    // Accessibility: attach before the window is first shown (required on
    // Windows). Without AccessKit in the build this reports UNSUPPORTED.
    e.build_a11y();
    e.caret = e.anchor = e.doc.size();
    mv_window_set_event_callback(e.window, Editor::on_event, &e);
    mv_window_set_text_input_enabled(e.window, true);
    e.relayout();
    // The document's text runs exist before the adapter is attached: on
    // Linux it can send its first snapshot right away, and AT-SPI clients
    // keep the interfaces (Text among them) an object had when they first
    // saw it.
    e.sync_a11y_text();
    mv_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    mv_window_get_surface(e.window, &surface);
    r = mv_a11y_tree_attach(e.a11y, &surface);
    e.update_a11y_window_bounds(); // then on every MV_EVENT_MOVE
    std::printf("accessibility: %s\n", r == MV_OK ? "published (UI Automation / AT-SPI)" : mv_result_string(r));
    std::fflush(stdout);
    mv_window_show(e.window);

    while (mv_poll_events()) {
        switch (e.caption_action.exchange(0)) { // caption buttons pressed from a screen reader
        case MV_HIT_MINIMIZE: mv_window_minimize(e.window); break;
        case MV_HIT_MAXIMIZE:
            if (mv_window_is_maximized(e.window)) {
                mv_window_restore(e.window);
            } else {
                mv_window_maximize(e.window);
            }
            break;
        case MV_HIT_CLOSE: e.close = true; break;
        default: break;
        }
        if (e.clear_requested.exchange(false)) {
            e.doc.clear();
            e.preedit.clear();
            e.caret = e.anchor = 0;
            e.scroll = 0.0f;
            e.relayout();
        }
        if (e.a11y_select_requested.exchange(false)) {
            e.apply_a11y_selection();
        }
        e.sync_a11y_text();
        mv_a11y_tree_publish(e.a11y); // sends only what changed, if anyone listens
        if (e.close) {
            break;
        }
        mv_wait_events(MV_WAIT_FOREVER);
    }

    mv_a11y_tree_destroy(e.a11y);
    mv_text_layout_destroy(e.chrome.title);
    mv_text_layout_destroy(e.button_label);
    mv_text_layout_destroy(e.layout);
    mv_font_destroy(e.ui_font);
    mv_font_destroy(e.font);
    mv_text_context_destroy(e.text);
    mv_canvas_destroy(e.canvas);
    mv_window_destroy(e.window);
    return 0;
}
