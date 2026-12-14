// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Library mode (Layer 1 only): a small multi-line, multi-script text editor
// for checking Phase 2 by hand. It uses every Phase 2 module directly:
//
//   vexel-text    shaping, wrapping, bidi carets, selection rects, glyphs
//   vexel-render  glyph atlas quads on the canvas (any backend)
//   vexel-window  text input, IME composition (IMM32, XIM/IBus/Fcitx,
//                 text-input-v3), caret rect for the candidate window
//   vexel-a11y    the editor and its toolbar button published to Narrator /
//                 Accessibility Insights (UI Automation) and Orca (AT-SPI)
//
// Keys: arrows (visual left/right, bidi aware), Ctrl+arrows (words),
// Up/Down, Home/End, Shift to select, Ctrl+A, Backspace/Delete, Enter, Tab.
// Mouse: click to place the caret, drag to select, wheel to scroll.
// Toolbar: "Clear" button (also invokable from a screen reader).
//
// The loop blocks in vx_wait_events(VX_WAIT_FOREVER) whenever nothing
// changes, and only invalidated areas are repainted, so idle stays at 0%.
//
// Usage: text_editor [--frames N] [--file PATH] [--font "Family, ..."]
//   --frames N   close after N painted frames (smoke test)
//   --file PATH  open a UTF-8 text file instead of the built-in sample

#include <vexel/a11y.h>
#include <vexel/vexel.h>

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
    "VexelUI text editor: type, select, and use your input method here.\n"
    "Русский текст, ελληνικά, and English in one line.\n"
    "\xD8\xA7\xD9\x84\xD8\xB9\xD8\xB1\xD8\xA8\xD9\x8A\xD8\xA9 \xD9\x85\xD9\x86 "
    "\xD8\xA7\xD9\x84\xD9\x8A\xD9\x85\xD9\x8A\xD9\x86 with English 2026 inside.\n"
    "\xD7\xA2\xD7\x91\xD7\xA8\xD7\x99\xD7\xAA \xD7\x95\xD7\x92\xD7\x9D VexelUI.\n"
    "\xE0\xA4\xB9\xE0\xA4\xBF\xE0\xA4\xA8\xE0\xA5\x8D\xE0\xA4\xA6\xE0\xA5\x80 "
    "\xE0\xA4\xAE\xE0\xA5\x87\xE0\xA4\x82 \xE0\xA4\xB2\xE0\xA4\xBF\xE0\xA4\x96\xE0\xA4\xBE.\n"
    "\xE4\xB8\xAD\xE6\x96\x87\xE8\xBE\x93\xE5\x85\xA5\xE6\xB3\x95\xE6\xB5\x8B\xE8\xAF\x95\xE3\x80\x82"
    "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xE3\x81\xAE\xE5\x85\xA5\xE5\x8A\x9B\xE3\x80\x82"
    "\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4 \xEC\x9E\x85\xEB\xA0\xA5.\n"
    "Emoji: \xF0\x9F\x98\x80 \xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD\n";

constexpr float kToolbarHeight = 44.0f;
constexpr float kMargin = 16.0f;
const vx_rect kClearButton{12.0f, 8.0f, 88.0f, 28.0f};

struct Editor {
    vx_window *window = nullptr;
    vx_canvas *canvas = nullptr;
    vx_text_context *text = nullptr;
    vx_font *font = nullptr;
    vx_font *ui_font = nullptr;
    vx_text_layout *layout = nullptr;       // document (with any preedit spliced in)
    vx_text_layout *button_label = nullptr; // "Clear"
    vx_a11y_tree *a11y = nullptr;
    vx_a11y_node *a11y_editor = nullptr;
    vx_a11y_node *a11y_clear = nullptr;
    std::atomic<bool> clear_requested{false};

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

    // ---- text ---------------------------------------------------------------

    void relayout() {
        vx_text_layout_destroy(layout);
        layout = nullptr;
        std::string shown = doc;
        shown.insert(caret, preedit);
        vx_text_layout_desc d{};
        d.struct_size = sizeof(d);
        d.utf8 = shown.data();
        d.utf8_length = shown.size();
        d.font = font;
        d.max_width = std::max(50.0f, width - 2.0f * kMargin);
        vx_text_layout_create(text, &d, &layout);
        update_ime_rect();
        update_a11y();
        vx_window_invalidate_rect(window, nullptr);
    }

    // Caret position in the shown text (the preedit sits at `caret`).
    size_t shown_caret() const {
        if (preedit.empty()) {
            return caret;
        }
        return caret + static_cast<size_t>(preedit_cursor >= 0 ? preedit_cursor : static_cast<int32_t>(preedit.size()));
    }

    vx_rect caret_rect() const {
        vx_rect r{0.0f, 0.0f, 0.0f, 0.0f};
        if (layout != nullptr) {
            vx_text_layout_caret_rect(layout, shown_caret(), &r);
        }
        r.x += kMargin;
        r.y += kToolbarHeight + kMargin - scroll;
        return r;
    }

    void update_ime_rect() {
        const vx_rect r = caret_rect();
        vx_window_set_text_input_rect(window, &r);
    }

    void keep_caret_visible() {
        const vx_rect r = caret_rect();
        const float top = kToolbarHeight;
        if (r.y < top) {
            scroll -= top - r.y;
        } else if (r.y + r.height > height) {
            scroll += r.y + r.height - height;
        }
        clamp_scroll();
    }

    void clamp_scroll() {
        vx_text_metrics m{};
        if (layout != nullptr) {
            vx_text_layout_get_metrics(layout, &m);
        }
        const float max_scroll = std::max(0.0f, m.height + 2.0f * kMargin - (height - kToolbarHeight));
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
            (motion == VX_CARET_VISUAL_LEFT || motion == VX_CARET_VISUAL_RIGHT)) {
            caret = anchor = motion == VX_CARET_VISUAL_LEFT ? std::min(caret, anchor) : std::max(caret, anchor);
        } else {
            size_t out = caret;
            vx_text_layout_move_caret(layout, caret, motion, &out);
            caret = out;
            if (!extend) {
                anchor = caret;
            }
        }
        update_ime_rect();
        keep_caret_visible();
        update_a11y();
        vx_window_invalidate_rect(window, nullptr);
    }

    size_t hit(vx_point p) const {
        size_t out = 0;
        if (layout != nullptr) {
            vx_text_layout_hit_test(layout, vx_point{p.x - kMargin, p.y - kToolbarHeight - kMargin + scroll}, &out);
        }
        return std::min(out, doc.size());
    }

    // ---- accessibility ------------------------------------------------------

    void build_a11y() {
        vx_a11y_tree_create(&a11y);
        vx_a11y_node *root = vx_a11y_tree_root(a11y);
        vx_a11y_node_set_label(root, "VexelUI text editor");
        vx_a11y_node_add_child(root, VX_A11Y_ROLE_BUTTON, &a11y_clear);
        vx_a11y_node_set_label(a11y_clear, "Clear");
        vx_a11y_node_set_description(a11y_clear, "Delete all text");
        vx_a11y_node_set_bounds(a11y_clear, &kClearButton);
        vx_a11y_node_set_state(a11y_clear, VX_A11Y_STATE_FOCUSABLE);
        vx_a11y_node_add_action(a11y_clear, VX_A11Y_ACTION_CLICK);
        vx_a11y_node_add_child(root, VX_A11Y_ROLE_MULTILINE_TEXT_INPUT, &a11y_editor);
        vx_a11y_node_set_label(a11y_editor, "Document");
        vx_a11y_node_set_state(a11y_editor, VX_A11Y_STATE_FOCUSABLE);
        vx_a11y_node_add_action(a11y_editor, VX_A11Y_ACTION_FOCUS);
        vx_a11y_tree_set_focus(a11y, vx_a11y_node_get_id(a11y_editor));
        vx_a11y_tree_set_action_handler(a11y, on_a11y_action, this);
    }

    // May run on AccessKit's thread: only flag it and wake the loop.
    static void on_a11y_action(const vx_a11y_action_request *request, void *userdata) {
        auto *self = static_cast<Editor *>(userdata);
        if (request->action == VX_A11Y_ACTION_CLICK && request->target == vx_a11y_node_get_id(self->a11y_clear)) {
            self->clear_requested.store(true);
            vx_wake_event_loop();
        }
    }

    void update_a11y() {
        if (a11y == nullptr) {
            return;
        }
        const vx_rect editor{0.0f, kToolbarHeight, width, std::max(0.0f, height - kToolbarHeight)};
        vx_a11y_node_set_bounds(a11y_editor, &editor);
        vx_a11y_node_set_value(a11y_editor, doc.c_str());
    }

    // ---- painting -----------------------------------------------------------

    static void draw_glyphs(const vx_image_view *atlas, const vx_image_quad *quads, size_t count, void *userdata) {
        auto *self = static_cast<Editor *>(userdata);
        vx_canvas_draw_image_quads(self->canvas, atlas, quads, count, vx_color{0.08f, 0.08f, 0.1f, 1.0f});
    }

    void paint(const vx_irect &damage) {
        if (vx_canvas_begin_frame(canvas, &damage) != VX_OK) {
            return;
        }
        vx_canvas_clear(canvas, vx_color{1.0f, 1.0f, 1.0f, 1.0f});
        const vx_rect toolbar{0.0f, 0.0f, width, kToolbarHeight};
        vx_canvas_fill_rect(canvas, &toolbar, vx_color{0.94f, 0.94f, 0.96f, 1.0f});
        const vx_corner_radii round{6.0f, 6.0f, 6.0f, 6.0f};
        vx_canvas_fill_rounded_rect(canvas, &kClearButton, &round, vx_color{0.85f, 0.87f, 0.92f, 1.0f});
        if (button_label != nullptr) {
            vx_text_metrics m{};
            vx_text_layout_get_metrics(button_label, &m);
            const vx_point at{kClearButton.x + (kClearButton.width - m.width) * 0.5f,
                              kClearButton.y + (kClearButton.height - m.height) * 0.5f};
            vx_text_layout_draw(button_label, at, scale, nullptr, draw_glyphs, this);
        }

        const vx_rect view{0.0f, kToolbarHeight, width, std::max(0.0f, height - kToolbarHeight)};
        vx_canvas_push_clip(canvas, &view);
        const vx_point origin{kMargin, kToolbarHeight + kMargin - scroll};
        if (layout != nullptr) {
            // Selection (in document offsets; no preedit while selecting).
            if (caret != anchor && preedit.empty()) {
                std::vector<vx_rect> rects(16);
                size_t n = 0;
                if (vx_text_layout_selection_rects(layout, anchor, caret, rects.data(), rects.size(), &n) ==
                    VX_ERROR_LIMIT_REACHED) {
                    rects.resize(n);
                    vx_text_layout_selection_rects(layout, anchor, caret, rects.data(), rects.size(), &n);
                }
                for (size_t i = 0; i < std::min(n, rects.size()); ++i) {
                    vx_rect r = rects[i];
                    r.x += origin.x;
                    r.y += origin.y;
                    vx_canvas_fill_rect(canvas, &r,
                                        focused ? vx_color{0.65f, 0.78f, 1.0f, 1.0f} : vx_color{0.85f, 0.85f, 0.88f, 1.0f});
                }
            }
            vx_text_layout_draw(layout, origin, scale, &view, draw_glyphs, this);
            // Preedit underline: one rect per line piece of the composition.
            if (!preedit.empty()) {
                vx_rect rects[16];
                size_t n = 0;
                vx_text_layout_selection_rects(layout, caret, caret + preedit.size(), rects, 16, &n);
                for (size_t i = 0; i < std::min<size_t>(n, 16); ++i) {
                    const vx_rect u{rects[i].x + origin.x, rects[i].y + origin.y + rects[i].height - 2.0f,
                                    rects[i].width, 1.5f};
                    vx_canvas_fill_rect(canvas, &u, vx_color{0.2f, 0.3f, 0.8f, 1.0f});
                }
            }
            if (focused) {
                vx_rect c = caret_rect();
                c.width = 1.5f;
                vx_canvas_fill_rect(canvas, &c, vx_color{0.0f, 0.0f, 0.0f, 1.0f});
            }
        }
        vx_canvas_pop_clip(canvas);
        vx_canvas_end_frame(canvas);
        ++frames;
        if (max_frames > 0) { // smoke test: keep painting until N frames
            if (frames >= max_frames) {
                close = true;
            } else {
                vx_window_invalidate_rect(window, nullptr);
            }
        }
    }

    // ---- input --------------------------------------------------------------

    void on_key(const vx_event_key &k) {
        if (!k.pressed) {
            return;
        }
        const bool shift = (k.modifiers & VX_MOD_SHIFT) != 0U;
        const bool ctrl = (k.modifiers & (VX_MOD_CTRL | VX_MOD_SUPER)) != 0U;
        if (!preedit.empty()) {
            return; // the IME owns the keys while composing
        }
        switch (k.keycode) {
        case VX_KEY_LEFT: move(ctrl ? VX_CARET_PREV_WORD : VX_CARET_VISUAL_LEFT, shift); break;
        case VX_KEY_RIGHT: move(ctrl ? VX_CARET_NEXT_WORD : VX_CARET_VISUAL_RIGHT, shift); break;
        case VX_KEY_UP: move(VX_CARET_LINE_UP, shift); break;
        case VX_KEY_DOWN: move(VX_CARET_LINE_DOWN, shift); break;
        case VX_KEY_HOME: move(VX_CARET_LINE_START, shift); break;
        case VX_KEY_END: move(VX_CARET_LINE_END, shift); break;
        case VX_KEY_ENTER: replace_selection("\n"); break;
        case VX_KEY_TAB: replace_selection("    "); break;
        case VX_KEY_BACKSPACE:
            if (caret == anchor && caret > 0) {
                anchor = vx_utf8_prev_grapheme(doc.data(), doc.size(), caret);
            }
            replace_selection("");
            break;
        case VX_KEY_DELETE:
            if (caret == anchor && caret < doc.size()) {
                anchor = vx_utf8_next_grapheme(doc.data(), doc.size(), caret);
            }
            replace_selection("");
            break;
        case VX_KEY_A:
            if (ctrl) {
                anchor = 0;
                caret = doc.size();
                update_a11y();
                vx_window_invalidate_rect(window, nullptr);
            }
            break;
        default: break;
        }
    }

    void on_composition() {
        char buf[256];
        int32_t cursor = -1;
        const size_t n = vx_window_get_ime_composition(window, buf, sizeof(buf), &cursor);
        if (n > 0 && caret != anchor) {
            replace_selection(""); // composing replaces the selection
        }
        preedit.assign(buf, std::min(n, sizeof(buf) - 1));
        preedit_cursor = cursor;
        relayout();
        keep_caret_visible();
    }

    static bool on_event(const vx_event *ev, void *userdata) {
        auto &e = *static_cast<Editor *>(userdata);
        switch (ev->type) {
        case VX_EVENT_CLOSE_REQUESTED: e.close = true; break;
        case VX_EVENT_RESIZE: {
            vx_surface_desc surface{};
            vx_window_get_surface(e.window, &surface);
            vx_canvas_resize(e.canvas, &surface);
            e.width = static_cast<float>(ev->data.resize.width);
            e.height = static_cast<float>(ev->data.resize.height);
            e.relayout();
            e.clamp_scroll();
            break;
        }
        case VX_EVENT_DPI_CHANGED:
            e.scale = vx_window_get_dpi_scale(e.window);
            vx_a11y_tree_set_scale(e.a11y, e.scale);
            vx_window_invalidate_rect(e.window, nullptr);
            break;
        case VX_EVENT_FOCUS:
            e.focused = ev->data.focus.focused;
            vx_a11y_tree_set_window_focused(e.a11y, e.focused);
            vx_window_invalidate_rect(e.window, nullptr);
            break;
        case VX_EVENT_PAINT: e.paint(ev->data.paint.damage); break;
        case VX_EVENT_TEXT_INPUT:
            e.preedit.clear();
            e.replace_selection(ev->data.text.utf8);
            break;
        case VX_EVENT_IME_COMPOSITION: e.on_composition(); break;
        case VX_EVENT_KEY: e.on_key(ev->data.key); break;
        case VX_EVENT_MOUSE_BUTTON: {
            const vx_event_mouse &m = ev->data.mouse;
            if (m.button != VX_MOUSE_LEFT) {
                break;
            }
            if (m.pressed && App_contains(kClearButton, m.position)) {
                e.clear_requested.store(true);
            } else if (m.pressed && m.position.y > kToolbarHeight && e.preedit.empty()) {
                e.caret = e.hit(m.position);
                if ((m.modifiers & VX_MOD_SHIFT) == 0U) {
                    e.anchor = e.caret;
                }
                e.dragging = true;
                e.update_ime_rect();
                vx_window_invalidate_rect(e.window, nullptr);
            } else if (!m.pressed) {
                e.dragging = false;
            }
            break;
        }
        case VX_EVENT_MOUSE_MOVE:
            if (e.dragging) {
                e.caret = e.hit(ev->data.mouse.position);
                e.update_ime_rect();
                vx_window_invalidate_rect(e.window, nullptr);
            }
            break;
        case VX_EVENT_MOUSE_WHEEL:
            e.scroll -= ev->data.wheel.delta_y * 48.0f;
            e.clamp_scroll();
            e.update_ime_rect();
            vx_window_invalidate_rect(e.window, nullptr);
            break;
        default: break;
        }
        return true;
    }

    static bool App_contains(const vx_rect &r, vx_point p) {
        return p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height;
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
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            e.max_frames = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--file") == 0 && i + 1 < argc) {
            e.doc = read_file(argv[++i]);
        } else if (std::strcmp(argv[i], "--font") == 0 && i + 1 < argc) {
            family = argv[++i];
        }
    }

    vx_window_desc desc{};
    desc.struct_size = sizeof(desc);
    desc.title = "VexelUI text editor";
    desc.width = 900;
    desc.height = 600;
    desc.flags = VX_WINDOW_RESIZABLE | VX_WINDOW_HIDDEN; // shown after the a11y attach
    vx_result r = vx_window_create(&desc, &e.window);
    if (r != VX_OK) {
        std::fprintf(stderr, "vx_window_create: %s\n", vx_result_string(r));
        return 1;
    }
    vx_canvas_desc cdesc{};
    cdesc.struct_size = sizeof(cdesc);
    cdesc.backend = VX_RENDER_BACKEND_AUTO;
    vx_window_get_surface(e.window, &cdesc.surface);
    r = vx_canvas_create(&cdesc, &e.canvas);
    if (r != VX_OK) {
        std::fprintf(stderr, "vx_canvas_create: %s\n", vx_result_string(r));
        vx_window_destroy(e.window);
        return 1;
    }
    e.scale = vx_window_get_dpi_scale(e.window);
    int32_t w = 0;
    int32_t h = 0;
    vx_window_get_size(e.window, &w, &h);
    e.width = static_cast<float>(w);
    e.height = static_cast<float>(h);

    vx_text_context_create(&e.text);
    vx_font_desc fd{};
    fd.struct_size = sizeof(fd);
    fd.family = family;
    fd.size = 17.0f;
    vx_font_create(e.text, &fd, &e.font);
    fd.size = 14.0f;
    fd.weight = VX_FONT_WEIGHT_MEDIUM;
    vx_font_create(e.text, &fd, &e.ui_font);
    vx_text_layout_desc ld{};
    ld.struct_size = sizeof(ld);
    ld.utf8 = "Clear";
    ld.utf8_length = 5;
    ld.font = e.ui_font;
    vx_text_layout_create(e.text, &ld, &e.button_label);

    // Accessibility: attach before the window is first shown (required on
    // Windows). Without AccessKit in the build this reports UNSUPPORTED.
    e.build_a11y();
    vx_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    vx_window_get_surface(e.window, &surface);
    r = vx_a11y_tree_attach(e.a11y, &surface);
    std::printf("accessibility: %s\n", r == VX_OK ? "published (UI Automation / AT-SPI)" : vx_result_string(r));
    std::fflush(stdout);

    e.caret = e.anchor = e.doc.size();
    vx_window_set_event_callback(e.window, Editor::on_event, &e);
    vx_window_set_text_input_enabled(e.window, true);
    e.relayout();
    vx_window_show(e.window);

    while (vx_poll_events()) {
        if (e.clear_requested.exchange(false)) {
            e.doc.clear();
            e.preedit.clear();
            e.caret = e.anchor = 0;
            e.scroll = 0.0f;
            e.relayout();
        }
        vx_a11y_tree_publish(e.a11y); // sends only what changed, if anyone listens
        if (e.close) {
            break;
        }
        vx_wait_events(VX_WAIT_FOREVER);
    }

    vx_a11y_tree_destroy(e.a11y);
    vx_text_layout_destroy(e.button_label);
    vx_text_layout_destroy(e.layout);
    vx_font_destroy(e.ui_font);
    vx_font_destroy(e.font);
    vx_text_context_destroy(e.text);
    vx_canvas_destroy(e.canvas);
    vx_window_destroy(e.window);
    return 0;
}
