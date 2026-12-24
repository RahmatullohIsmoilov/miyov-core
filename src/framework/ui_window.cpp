// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2): framework windows.
//
// A mv_ui_window owns one miyov-window window, its canvas, its miyov-a11y
// tree and the widget tree. It draws the chrome preset (title bar and
// caption buttons) and answers the platform hit test for it, routes input
// to widgets (pointer capture, hover, keyboard focus ring, shortcuts,
// overlays), lays the tree out with miyov-layout, and turns every change
// into dirty rectangles: only damaged areas are repainted, and nothing at
// all happens while nothing changes.

#include <ui_internal.hpp>
#include <miyov_abi.hpp>

#include <algorithm>
#include <initializer_list>
#include <cmath>
#include <cstring>
#include <new>

namespace miyov::ui {

namespace {

bool event_handler(const mv_event *event, void *userdata) {
    return static_cast<UiWindow *>(userdata)->handle_event(*event);
}

uint32_t hit_test_handler(mv_window *window, mv_point p, void *userdata) {
    (void)window;
    return static_cast<UiWindow *>(userdata)->chrome_hit_test(p);
}

// May run on an AccessKit thread: queue it for the UI thread.
void a11y_action_handler(const mv_a11y_action_request *request, void *userdata) {
    auto *self = static_cast<UiWindow *>(userdata);
    A11yAction a;
    a.action = request->action;
    a.target = request->target;
    a.anchor = request->anchor;
    a.focus = request->focus;
    try {
        a.value = request->value_utf8 != nullptr ? request->value_utf8 : "";
        std::lock_guard<std::mutex> lock(self->a11y_mutex);
        self->a11y_queue.push_back(std::move(a));
    } catch (const std::bad_alloc &) {
        return;
    }
    mv_wake_event_loop();
}

bool is_drawn_preset(uint32_t chrome) {
    return chrome == MV_CHROME_MACOS || chrome == MV_CHROME_WIN11 || chrome == MV_CHROME_LINUX ||
           chrome == MV_CHROME_NONE;
}

mv_irect to_physical(const mv_rect &r, float scale, int32_t max_w, int32_t max_h) {
    const auto x0 = static_cast<int32_t>(std::floor(r.x * scale));
    const auto y0 = static_cast<int32_t>(std::floor(r.y * scale));
    const auto x1 = static_cast<int32_t>(std::ceil((r.x + r.width) * scale));
    const auto y1 = static_cast<int32_t>(std::ceil((r.y + r.height) * scale));
    const int32_t cx0 = std::clamp(x0, 0, max_w);
    const int32_t cy0 = std::clamp(y0, 0, max_h);
    const int32_t cx1 = std::clamp(x1, 0, max_w);
    const int32_t cy1 = std::clamp(y1, 0, max_h);
    return mv_irect{cx0, cy0, std::max(0, cx1 - cx0), std::max(0, cy1 - cy0)};
}

} // namespace

UiWindow::UiWindow(App &a) : app(a) {}

UiWindow::~UiWindow() {
    app.window_gone(this);
    cancel_tooltip_timer();
    tooltip_shown = nullptr;
    tooltip_pending = nullptr;
    overlays.clear();
    focus = nullptr;
    hover = nullptr;
    capture = nullptr;
    if (root) {
        root.reset(); // widgets first: they remove their layout and a11y nodes
    }
    root_node.reset();
    if (a11y_tree != nullptr) {
        mv_a11y_tree_destroy(a11y_tree);
        a11y_tree = nullptr;
    }
    if (canvas != nullptr) {
        mv_canvas_destroy(canvas);
        canvas = nullptr;
    }
    if (window != nullptr) {
        mv_window_destroy(window);
        window = nullptr;
    }
}

std::string UiWindow::font_family() const {
    return app.font_family.empty() ? std::string(preset_font_family(chrome)) : app.font_family;
}

void UiWindow::refresh_theme() {
    const char *builtin = builtin_theme_name(chrome, app.scheme);
    const std::string name = app.theme.empty() ? std::string(builtin) : app.theme;
    resolve_theme(name, builtin, theme);
    apply_app_overrides(app, theme);
    ++theme_generation;
    // Colors alone change nothing in the layout; a different font (size,
    // family chain resolving to another face) re-measures every widget.
    mv_font *const text_font = app.font(font_family(), theme.font_size, MV_FONT_WEIGHT_REGULAR);
    const bool fonts_changed = text_font != last_font_;
    last_font_ = text_font;
    if (root) {
        std::vector<mv_widget *> stack{root.get()};
        while (!stack.empty()) {
            mv_widget *w = stack.back();
            stack.pop_back();
            w->on_theme_changed();
            if (fonts_changed && w->node != nullptr) {
                mv_layout_node_mark_dirty(w->node);
            }
            for (auto &c : w->children) {
                stack.push_back(c.get());
            }
        }
    }
    layout_chrome();
    request_layout();
    damage(mv_rect{0.0f, 0.0f, width, height});
}

mv_result UiWindow::init(const mv_ui_window_desc &desc) {
    chrome = desc.chrome == MV_CHROME_APP_DEFAULT ? app.chrome : desc.chrome;
    if (chrome > MV_CHROME_LINUX) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    borderless = chrome != MV_CHROME_NATIVE;
    title = utf8_copy(desc.title);
    mv_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.title = desc.title;
    wd.width = desc.width;
    wd.height = desc.height;
    wd.flags = (desc.flags & (MV_WINDOW_RESIZABLE | MV_WINDOW_TRANSPARENT)) | MV_WINDOW_HIDDEN;
    if (borderless) {
        wd.flags |= MV_WINDOW_BORDERLESS | MV_WINDOW_ROUNDED | MV_WINDOW_SHADOW;
    }
    wd.chrome = chrome;
    startup_mark("mv_ui_window_create");
    if (const mv_result r = mv_window_create(&wd, &window); r != MV_OK) {
        return r;
    }
    startup_mark("  window created");
    mv_window_set_event_callback(window, event_handler, this);
    if (borderless) {
        mv_window_set_hit_test_callback(window, hit_test_handler, this);
    }
    int32_t w = 0;
    int32_t h = 0;
    mv_window_get_size(window, &w, &h);
    width = static_cast<float>(w);
    height = static_cast<float>(h);
    scale = mv_window_get_dpi_scale(window);
    maximized = mv_window_is_maximized(window);

    if (const mv_result r = mv_a11y_tree_create(&a11y_tree); r != MV_OK) {
        return r;
    }
    mv_a11y_node *a11y_root = mv_a11y_tree_root(a11y_tree);
    mv_a11y_node_set_label(a11y_root, title.c_str());
    apply_language(app, *this);
    mv_a11y_tree_set_action_handler(a11y_tree, a11y_action_handler, this);
    static const char *const kCaptionLabels[3] = {"Minimize", "Maximize", "Close"};
    static const uint32_t kRegions[3] = {MV_HIT_MINIMIZE, MV_HIT_MAXIMIZE, MV_HIT_CLOSE};
    for (int i = 0; i < 3; ++i) {
        caption[i].region = kRegions[i];
        mv_a11y_node_add_child(a11y_root, MV_A11Y_ROLE_BUTTON, &caption[i].a11y);
        mv_a11y_node_set_label(caption[i].a11y, kCaptionLabels[i]);
        mv_a11y_node_add_action(caption[i].a11y, MV_A11Y_ACTION_CLICK);
    }
    startup_mark("  a11y tree created");

    refresh_theme();
    startup_mark("  theme and fonts");

    root = make_widget(MV_WIDGET_COLUMN, this);
    mv_layout_node *rn = nullptr;
    if (mv_layout_node_create(&rn) != MV_OK) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    root_node.reset(rn);
    root->node = rn;
    mv_layout_style st{};
    mv_layout_style_init(&st, sizeof(st));
    st.direction = MV_FLEX_COLUMN;
    st.row_gap = 10.0f;
    st.align_items = MV_ALIGN_START;
    st.padding = mv_edges{16.0f, 16.0f, 16.0f, 16.0f};
    mv_layout_node_set_style(rn, &st);
    if (mv_a11y_node_add_child(a11y_root, MV_A11Y_ROLE_GROUP, &root->a11y) == MV_OK) {
        register_node(root.get(), root->a11y);
    }
    layout_chrome();
    request_layout();

    // A visible window is shown before its canvas is made: showing it takes
    // the OS 15-20 ms on Windows, the time the GPU device that mv_app_create
    // started on a thread (mv_render_prewarm) needs to be ready. Nothing is
    // drawn before the first paint event, which comes after the canvas.
    const bool visible = (desc.flags & MV_WINDOW_HIDDEN) == 0U;
    mv_result shown = MV_OK;
    if (visible) {
        shown = show_native();
    }

    mv_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    mv_window_get_surface(window, &surface);
    mv_canvas_desc cd{};
    cd.struct_size = sizeof(cd);
    cd.backend = MV_RENDER_BACKEND_AUTO;
    cd.surface = &surface;
    if (const mv_result r = mv_canvas_create(&cd, &canvas); r != MV_OK) {
        return r;
    }
    startup_mark("  canvas created");

    if (visible) {
        finish_show();
    }
    return shown;
}

mv_result UiWindow::show() {
    if (window == nullptr) {
        return MV_ERROR_INVALID_STATE;
    }
    const mv_result r = show_native();
    finish_show();
    return r;
}

mv_result UiWindow::show_native() {
    // UI Automation wants the provider before the window is first shown.
    mv_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    mv_window_get_surface(window, &surface);
    const mv_result attached = mv_a11y_tree_attach(a11y_tree, &surface);
    (void)attached; // unsupported (headless, no AccessKit) is fine
    startup_mark("  a11y attached");
    const mv_result r = mv_window_show(window);
    startup_mark("  window shown");
    return r;
}

void UiWindow::finish_show() {
    update_a11y_window_bounds();
    mv_a11y_tree_set_window_focused(a11y_tree, mv_window_is_focused(window));
    damage(mv_rect{0.0f, 0.0f, width, height});
    flush();
    startup_mark("  first flush");
}

void UiWindow::destroy_resources() {
    closed = true;
    overlays.clear();
    capture = nullptr;
    if (a11y_tree != nullptr) {
        mv_a11y_tree_detach(a11y_tree);
    }
}

void UiWindow::release_native() {
    if (!closed) {
        return;
    }
    if (canvas != nullptr) {
        mv_canvas_destroy(canvas);
        canvas = nullptr;
    }
    if (window != nullptr) {
        mv_window_destroy(window);
        window = nullptr;
    }
}

// ---- damage and layout --------------------------------------------------------

void UiWindow::request_layout() { layout_dirty = true; }

static float area_of(const mv_rect &r) { return empty(r) ? 0.0f : r.width * r.height; }

void UiWindow::damage(const mv_rect &r) {
    const mv_rect clipped = intersect(r, mv_rect{0.0f, 0.0f, width, height});
    if (empty(clipped)) {
        return;
    }
    pending_damage = unite(pending_damage, clipped);
    // Keep the parts apart unless joining two costs little extra area.
    mv_rect part = clipped;
    for (size_t i = 0; i < damage_part_count;) {
        const mv_rect joined = unite(damage_parts[i], part);
        if (area_of(joined) <= (area_of(damage_parts[i]) + area_of(part)) * 1.25f) {
            part = joined;
            damage_parts[i] = damage_parts[--damage_part_count];
            i = 0; // the grown part may now reach another one
        } else {
            ++i;
        }
    }
    if (damage_part_count < kDamageParts) {
        damage_parts[damage_part_count++] = part;
        return;
    }
    // Too many: everything becomes one part.
    for (size_t i = 0; i < damage_part_count; ++i) {
        part = unite(part, damage_parts[i]);
    }
    damage_parts[0] = part;
    damage_part_count = 1;
}

void UiWindow::request_dim() {
    dim_pending = true;
}

void UiWindow::flush() {
    if (closed) {
        return;
    }
    if (layout_dirty) {
        layout_now();
    }
    if (dim_pending) {
        const mv_rect all{0.0f, 0.0f, width, height};
        mv_window_invalidate_rect(window, &all);
    }
    if (!empty(pending_damage)) {
        mv_window_invalidate_rect(window, &pending_damage);
        flushed_damage = unite(flushed_damage, pending_damage);
        pending_damage = mv_rect{0.0f, 0.0f, 0.0f, 0.0f};
    }
    publish_a11y();
    startup_mark("  a11y published");
}

mv_rect UiWindow::content_rect() const {
    const float t = titlebar_height();
    return mv_rect{0.0f, t, width, std::max(0.0f, height - t)};
}

void UiWindow::layout_now() {
    layout_dirty = false;
    if (!root) {
        return;
    }
    const uint64_t t0 = now_ns();
    startup_mark("layout");
    const mv_rect content = content_rect();
    mv_layout_compute(root_node.get(), mv_size{content.width, content.height});
    startup_mark("  measured");
    place(root.get(), mv_point{content.x, content.y}, content);
    for (mv_widget *o : overlays) {
        layout_overlay(o);
    }
    layout_toasts();
    startup_mark("  placed");
    stats.last_layout_ms = static_cast<double>(now_ns() - t0) / 1.0e6;
    unpainted_layout_ms += stats.last_layout_ms; // counted in the next frame's time
}

void UiWindow::place(mv_widget *w, mv_point origin, const mv_rect &clip) {
    mv_rect f{0.0f, 0.0f, 0.0f, 0.0f};
    mv_layout_node_get_frame(w->node, &f);
    const mv_rect abs{origin.x + f.x, origin.y + f.y, f.width, f.height};
    const mv_rect vis = w->shown ? intersect(abs, clip) : mv_rect{0.0f, 0.0f, 0.0f, 0.0f};
    if (!w->placed || !same_rect(abs, w->frame) || !same_rect(vis, w->visible)) {
        const float out = w->paint_outset();
        if (w->placed) {
            damage(inset(w->visible, -out, -out));
        }
        w->frame = abs;
        w->visible = vis;
        w->placed = true;
        damage(inset(vis, -out, -out));
        if (w->a11y != nullptr) {
            mv_a11y_node_set_bounds(w->a11y, &abs);
            a11y_dirty = true;
        }
    }
    mv_point offset{0.0f, 0.0f};
    w->placed_self(offset);
    const mv_rect child_clip = w->clips_children() ? intersect(clip, abs) : clip;
    for (auto &c : w->children) {
        if (c->overlay) {
            continue;
        }
        place(c.get(), mv_point{abs.x + offset.x, abs.y + offset.y}, child_clip);
    }
}

void UiWindow::layout_overlay(mv_widget *o) {
    if (o->popup_in_self()) {
        return; // its popup is part of the widget itself
    }
    mv_point origin{0.0f, 0.0f};
    o->placed_self(origin); // overlays compute their own root and position
    const mv_rect abs = o->frame;
    for (auto &c : o->children) {
        place(c.get(), mv_point{abs.x, abs.y}, abs);
    }
}

// ---- painting -----------------------------------------------------------------

void UiWindow::paint(const mv_irect &device_damage) {
    if (canvas == nullptr || closed) {
        return;
    }
    startup_mark("paint");
    if (layout_dirty) {
        layout_now(); // timed into unpainted_layout_ms
    }
    const uint64_t t0 = now_ns();
    int32_t pw = 0;
    int32_t ph = 0;
    mv_window_get_pixel_size(window, &pw, &ph);
    // What changed under the overlays this frame (for a modal that just
    // opened, only this is repainted before it dims the rest in place).
    const mv_rect changed = unite(pending_damage, flushed_damage);
    const bool dim_only = dim_pending && overlays.size() == 1 && overlays.back()->kind == MV_WIDGET_MODAL &&
                          tooltip_shown == nullptr;
    if (dim_pending && !dim_only) {
        damage(mv_rect{0.0f, 0.0f, width, height}); // not just a modal: repaint all
    }
    dim_pending = false;
    // Damage found by the layout pass joins this frame.
    mv_irect d = device_damage;
    if (dim_only) {
        d = mv_irect{0, 0, pw, ph}; // the dim covers the whole window
    }
    if (!empty(pending_damage)) {
        const mv_irect extra = to_physical(pending_damage, scale, pw, ph);
        pending_damage = mv_rect{0.0f, 0.0f, 0.0f, 0.0f};
        if (extra.width > 0 && extra.height > 0) {
            const int32_t x0 = std::min(d.x, extra.x);
            const int32_t y0 = std::min(d.y, extra.y);
            const int32_t x1 = std::max(d.x + d.width, extra.x + extra.width);
            const int32_t y1 = std::max(d.y + d.height, extra.y + extra.height);
            d = d.width > 0 && d.height > 0 ? mv_irect{x0, y0, x1 - x0, y1 - y0} : extra;
        }
    }
    if (d.width <= 0 || d.height <= 0) {
        return;
    }
    const mv_rect logical{static_cast<float>(d.x) / scale, static_cast<float>(d.y) / scale,
                          static_cast<float>(d.width) / scale, static_cast<float>(d.height) / scale};
    // Separate parts (see damage()): painted one by one, each under its own
    // clip, when together they cover much less than their bounding box. Only
    // when the frame's damage is exactly the parts' own (the OS adds nothing
    // of its own, such as an exposed area, that the parts could miss).
    mv_irect parts[kDamageParts];
    size_t part_count = 0;
    if (!dim_only && damage_part_count > 1U) {
        int64_t sum = 0;
        int32_t bx0 = pw;
        int32_t by0 = ph;
        int32_t bx1 = 0;
        int32_t by1 = 0;
        for (size_t i = 0; i < damage_part_count; ++i) {
            const mv_irect pr = to_physical(damage_parts[i], scale, pw, ph);
            if (pr.width <= 0 || pr.height <= 0) {
                continue;
            }
            parts[part_count++] = pr;
            sum += static_cast<int64_t>(pr.width) * pr.height;
            bx0 = std::min(bx0, pr.x);
            by0 = std::min(by0, pr.y);
            bx1 = std::max(bx1, pr.x + pr.width);
            by1 = std::max(by1, pr.y + pr.height);
        }
        const bool same = bx0 == d.x && by0 == d.y && bx1 == d.x + d.width && by1 == d.y + d.height;
        if (part_count < 2U || !same || static_cast<double>(sum) > 0.7 * static_cast<double>(d.width) * d.height) {
            part_count = 0;
        }
    }
    damage_part_count = 0;
    if (mv_canvas_begin_frame(canvas, &d) != MV_OK) {
        return;
    }
    startup_mark("  frame begun");
    flushed_damage = mv_rect{0.0f, 0.0f, 0.0f, 0.0f};
    icons.build(scale, theme.titlebar_height >= 40.0f ? 8.0f : 10.0f);
    small_icons.build(scale, 12.0f);
    uint32_t widgets_painted = 0;
    // One pass over `area` (logical): the window, then the overlays on top.
    const auto paint_area = [&](const mv_rect &area, bool clipped) {
        const mv_rect under = dim_only ? intersect(changed, area) : area;
        Painter p(canvas, scale, theme, icons, small_icons, under);
        if (clipped) {
            p.push_clip(area);
        }
        if (!empty(under)) {
            if (dim_only) {
                p.push_clip(under);
            }
            mv_canvas_clear(canvas, theme.window_bg);
            const float t = titlebar_height();
            if (t > 0.0f && under.y < t) {
                paint_chrome(p);
            }
            const mv_rect content = content_rect();
            p.push_clip(content);
            paint_widget(root.get(), p);
            p.pop_clip();
            if (dim_only) {
                p.pop_clip();
            }
        }
        p.damage = area; // overlays: the whole area
        for (mv_widget *o : overlays) {
            o->paint_overlay(p);
            if (!o->popup_in_self()) {
                const mv_color saved = p.bg;
                p.bg = theme.surface;
                p.push_clip(o->frame);
                for (auto &c : o->children) {
                    paint_widget(c.get(), p);
                }
                p.pop_clip();
                p.bg = saved;
            }
        }
        if (tooltip_shown != nullptr) {
            tooltip_shown->paint_overlay(p);
        }
        for (mv_widget *t : toasts) {
            t->paint_overlay(p);
        }
        inspector_paint_target(this, p);
        paint_drop_highlight(p);
        if (clipped) {
            p.pop_clip();
        }
        widgets_painted += p.widgets_painted;
    };
    if (part_count == 0) {
        paint_area(logical, false);
    } else {
        for (size_t i = 0; i < part_count; ++i) {
            const mv_irect &pr = parts[i];
            paint_area(mv_rect{static_cast<float>(pr.x) / scale, static_cast<float>(pr.y) / scale,
                               static_cast<float>(pr.width) / scale, static_cast<float>(pr.height) / scale},
                       true);
        }
    }
    startup_mark("  widgets drawn");
    startup_paint_summary();
    mv_canvas_end_frame(canvas);
    const uint64_t t1 = now_ns();
    stats.frames++;
    // A frame is the layout its input caused (often run before the paint
    // event, when the input was handled) plus the paint itself.
    stats.last_frame_ms = static_cast<double>(t1 - t0) / 1.0e6 + unpainted_layout_ms;
    unpainted_layout_ms = 0.0;
    stats.worst_frame_ms = std::max(stats.worst_frame_ms, stats.last_frame_ms);
    stats.last_present_ns = t1;
    stats.last_damage = d;
    stats.last_widgets_painted = widgets_painted;
    app.frame_presented();
    prepare_fonts();
}

// Runs right after a frame was presented, outside its time: the first frame,
// and the first after the theme's font changed (chrome preset, family, size).
// Widgets draw in two weights, regular and semibold (table headers, group
// captions, dialog titles). Regular is resolved by the frame itself; semibold
// was resolved by whichever later frame first showed such a widget, and a
// family lookup is a system font search plus opening a new font file. Warm,
// that is 0.2-2 ms; the first time on a Windows machine (DirectWrite and the
// first read of SEGUISB.TTF) it took 9.8 ms on a fresh CI runner, a 19 ms
// frame. Resolving it here moves that cost to where nothing is being drawn.
//
// Resolving a face only maps its file. Its outlines and tables are read from
// disk by the first frame that draws a glyph from them: on a cold disk cache
// that was a 97 ms TabView frame on Windows CI (the Data tab's semibold
// header), and a major page fault in the same frame on Linux with the font
// files evicted. Both weights' files are read ahead here too, without waiting
// for the reads: this runs before the app's next loop step (widget_gallery
// --startup exits there), so it must not add to startup time.
void UiWindow::prepare_fonts() {
    if (last_font_ == nullptr || fonts_prepared_for_ == last_font_) {
        return;
    }
    fonts_prepared_for_ = last_font_;
    mv_font_prefetch(last_font_);
    if (mv_font *semibold = app.font(font_family(), theme.font_size, MV_FONT_WEIGHT_SEMIBOLD)) {
        mv_font_prefetch(semibold);
    }
}

void UiWindow::paint_widget(mv_widget *w, Painter &p) {
    if (!w->shown || !w->placed || w->overlay || empty(w->visible) || w->opacity <= 0.0f) {
        return; // hidden, scrolled out of its scroll view, or faded out
    }
    // Animations may fade (opacity) and slide (translation) a subtree.
    const mv_point saved_offset = p.offset;
    const float saved_opacity = p.opacity;
    // A widget may set the background its children blend with (a card's
    // surface); it must not leak to its siblings, or a partial repaint that
    // skips a sibling would draw other colors than a full one.
    const mv_color saved_bg = p.bg;
    p.offset = mv_point{p.offset.x + w->translation.x, p.offset.y + w->translation.y};
    // Focus rings draw up to 3 px outside the widget.
    if (empty(intersect(inset(p.at(w->visible), -w->paint_outset(), -w->paint_outset()), p.damage))) {
        p.offset = saved_offset;
        return;
    }
    p.opacity *= w->opacity;
    ++p.widgets_painted;
    if (startup_tracing()) {
        const uint64_t t0 = now_ns();
        w->paint(p);
        startup_paint_time(w->kind, static_cast<double>(now_ns() - t0) / 1.0e6);
    } else {
        w->paint(p);
    }
    if (!w->children.empty()) {
        const bool clip = w->clips_children();
        if (clip) {
            p.push_clip(w->visible);
        }
        for (auto &c : w->children) {
            paint_widget(c.get(), p);
        }
        if (clip) {
            p.pop_clip();
        }
        w->paint_overlay(p); // scroll bars on top of the content
    }
    p.offset = saved_offset;
    p.opacity = saved_opacity;
    p.bg = saved_bg;
}

// ---- chrome presets -------------------------------------------------------------

float UiWindow::titlebar_height() const {
    if (chrome == MV_CHROME_NATIVE || chrome == MV_CHROME_NONE || window == nullptr ||
        mv_window_has_system_frame(window)) {
        return 0.0f;
    }
    return theme.titlebar_height;
}

void UiWindow::layout_chrome() {
    const float h = titlebar_height();
    for (int i = 0; i < 3; ++i) {
        mv_rect &r = caption[i].rect;
        switch (chrome) {
        case MV_CHROME_WIN11: // 46 x 32 rectangles at the top right: minimize, maximize, close
            r = mv_rect{width - 46.0f * static_cast<float>(3 - i), 0.0f, 46.0f, h};
            break;
        case MV_CHROME_LINUX: { // 24 px circles at the right of the header bar
            const float cx = width - 23.0f - 34.0f * static_cast<float>(2 - i);
            r = mv_rect{cx - 14.0f, h * 0.5f - 14.0f, 28.0f, 28.0f};
            break;
        }
        case MV_CHROME_MACOS: { // traffic lights at the top left: close, minimize, zoom
            static const int slot[3] = {1, 2, 0}; // minimize, maximize, close
            const float cx = 20.0f + 20.0f * static_cast<float>(slot[i]);
            r = mv_rect{cx - 8.0f, h * 0.5f - 8.0f, 16.0f, 16.0f};
            break;
        }
        default:
            r = mv_rect{0.0f, 0.0f, 0.0f, 0.0f};
            break;
        }
        if (caption[i].a11y != nullptr) {
            const bool shown = h > 0.0f;
            mv_a11y_node_set_bounds(caption[i].a11y, &r);
            mv_a11y_node_set_state(caption[i].a11y, shown ? 0U : static_cast<uint32_t>(MV_A11Y_STATE_HIDDEN));
            if (i == 1) {
                mv_a11y_node_set_label(caption[i].a11y, maximized ? "Restore" : "Maximize");
            }
        }
    }
    a11y_dirty = true;
}

uint32_t UiWindow::chrome_hit_test(mv_point p) {
    const uint32_t edge = mv_window_default_hit_test(window, p);
    if (edge != MV_HIT_CLIENT && edge != MV_HIT_CAPTION) {
        return edge; // resize borders win
    }
    const float h = titlebar_height();
    if (h <= 0.0f || p.y >= h) {
        return MV_HIT_CLIENT;
    }
    for (const CaptionButton &b : caption) {
        if (contains(b.rect, p)) {
            return b.region;
        }
    }
    return MV_HIT_CAPTION;
}

void UiWindow::paint_chrome(Painter &p) {
    const float h = titlebar_height();
    const mv_rect bar{0.0f, 0.0f, width, h};
    p.fill(bar, theme.titlebar_bg);
    const mv_color ink = active ? theme.titlebar_text : theme.titlebar_inactive;
    for (int i = 0; i < 3; ++i) {
        const mv_rect &r = caption[i].rect;
        const mv_point c{r.x + r.width * 0.5f, r.y + r.height * 0.5f};
        const Icon icon = i == 0 ? Icon::Minimize : i == 2 ? Icon::Close : maximized ? Icon::Restore : Icon::Maximize;
        const bool hot = caption_hover == i;
        if (chrome == MV_CHROME_WIN11) {
            if (hot) {
                p.fill(r, i == 2 ? theme.caption_close_hover : theme.caption_hover);
            }
            p.icon(icon, c, hot && i == 2 ? mv_color{1.0f, 1.0f, 1.0f, 1.0f} : ink);
        } else if (chrome == MV_CHROME_LINUX) {
            const mv_rect circle{c.x - 12.0f, c.y - 12.0f, 24.0f, 24.0f};
            p.round(circle, 12.0f, hot ? theme.control_hover : mix(theme.titlebar_bg, theme.control_pressed, 0.6f));
            p.icon(icon, c, ink);
        } else if (chrome == MV_CHROME_MACOS) {
            // Minimize (yellow), zoom (green), close (red); each symbol is a
            // dark shade of its own button.
            static const mv_color fills[3] = {
                {0.996f, 0.737f, 0.180f, 1.0f}, {0.157f, 0.784f, 0.251f, 1.0f}, {1.0f, 0.373f, 0.341f, 1.0f}};
            static const mv_color symbols[3] = {
                {0.6f, 0.341f, 0.0f, 1.0f}, {0.0f, 0.392f, 0.0f, 1.0f}, {0.302f, 0.0f, 0.0f, 1.0f}};
            const bool lit = active || caption_hover >= 0;
            lights.build(p.scale);
            lights.draw(p.canvas, Light::Disc, c, p.scale, lit ? fills[i] : theme.titlebar_inactive);
            lights.draw(p.canvas, Light::Rim, c, p.scale, mv_color{0.0f, 0.0f, 0.0f, 0.14f});
            if (caption_hover >= 0) {
                // Symbols appear on hover, as on macOS.
                const Light symbol = i == 0      ? Light::Minimize
                                     : i == 2    ? Light::Close
                                     : maximized ? Light::Unzoom
                                                 : Light::Zoom;
                lights.draw(p.canvas, symbol, c, p.scale, symbols[i]);
            }
        }
    }
    mv_font *f = app.font(font_family(), chrome == MV_CHROME_WIN11 ? 12.0f : theme.font_size,
                          chrome == MV_CHROME_WIN11 ? MV_FONT_WEIGHT_REGULAR : MV_FONT_WEIGHT_SEMIBOLD);
    title_text.update(app.text, f, title, -1.0f);
    const mv_size ts = title_text.size();
    float x = chrome == MV_CHROME_WIN11 ? 14.0f : (width - ts.width) * 0.5f;
    if (chrome == MV_CHROME_MACOS) {
        x = std::max(x, 80.0f);
    }
    float right = width;
    if (chrome == MV_CHROME_WIN11 || chrome == MV_CHROME_LINUX) {
        right = caption[0].rect.x - 8.0f;
    }
    const mv_rect clip{0.0f, 0.0f, std::max(0.0f, right), h};
    p.text(title_text, mv_point{x, (h - ts.height) * 0.5f}, ink, &clip);
    if (chrome != MV_CHROME_WIN11) {
        p.fill(mv_rect{0.0f, h - 1.0f, width, 1.0f}, theme.surface_border);
    }
}

mv_result UiWindow::set_chrome(uint32_t preset) {
    if (preset > MV_CHROME_LINUX) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (preset == chrome) {
        return MV_OK;
    }
    // Drawn presets switch among themselves on the same borderless window;
    // the OS frame (NATIVE) is chosen when the window is created.
    if (borderless != is_drawn_preset(preset)) {
        return MV_ERROR_UNSUPPORTED;
    }
    const mv_result r = mv_window_set_chrome(window, preset);
    if (MV_FAILED(r)) {
        return r;
    }
    chrome = preset;
    caption_hover = -1;
    refresh_theme();
    damage(mv_rect{0.0f, 0.0f, width, height});
    flush();
    return MV_OK;
}

// ---- focus --------------------------------------------------------------------

void UiWindow::collect_focusable(mv_widget *w, std::vector<mv_widget *> &out) {
    if (!w->shown || w->exiting || !w->is_enabled_in_tree()) {
        return; // hidden, leaving (exit transition) or disabled
    }
    if (w->focusable()) {
        out.push_back(w);
    }
    if (w->roving_focus()) {
        // One Tab stop: the focused item, else the last one used, else the first.
        std::vector<mv_widget *> items;
        for (auto &c : w->children) {
            if (!c->overlay) {
                collect_focusable(c.get(), items);
            }
        }
        if (items.empty()) {
            return;
        }
        mv_widget *pick = items.front();
        for (mv_widget *cand : {focus, w->roving_current()}) {
            if (cand != nullptr && std::find(items.begin(), items.end(), cand) != items.end()) {
                pick = cand;
                break;
            }
        }
        out.push_back(pick);
        return;
    }
    for (auto &c : w->children) {
        if (!c->overlay) {
            collect_focusable(c.get(), out);
        }
    }
}

void UiWindow::focus_next(bool backward) {
    mv_widget *top = top_overlay();
    if (top != nullptr && top->kind != MV_WIDGET_MODAL) {
        top->close(); // Tab leaves a menu or an open dropdown
        top = top_overlay();
    }
    std::vector<mv_widget *> ring;
    if (top != nullptr) {
        for (auto &c : top->children) {
            collect_focusable(c.get(), ring);
        }
    } else if (root) {
        collect_focusable(root.get(), ring);
    }
    if (ring.empty()) {
        return;
    }
    auto it = std::find(ring.begin(), ring.end(), focus);
    mv_widget *next = nullptr;
    if (it == ring.end()) {
        next = backward ? ring.back() : ring.front();
    } else if (backward) {
        next = it == ring.begin() ? ring.back() : *(it - 1);
    } else {
        next = (it + 1) == ring.end() ? ring.front() : *(it + 1);
    }
    set_focus(next, true);
}

void UiWindow::set_focus(mv_widget *w, bool visible) {
    if (w == focus) {
        if (visible != focus_visible) {
            focus_visible = visible;
            if (focus != nullptr) {
                focus->invalidate();
            }
        }
        return;
    }
    mv_widget *old = focus;
    focus = w;
    focus_visible = visible;
    if (tooltip_shown != nullptr || tooltip_pending != nullptr) {
        hide_tooltip(); // focus moved: the old tooltip no longer applies
    }
    if (old != nullptr) {
        old->on_focus(false);
    }
    if (w != nullptr) {
        for (mv_widget *a = w->parent; a != nullptr; a = a->parent) {
            a->descendant_focused(w);
        }
        w->on_focus(true);
        if (visible) {
            mv_widget_scroll_into_view(w);
            // Keyboard focus shows the widget's tooltip at once (WCAG
            // 1.4.13: what the pointer reveals, the keyboard reveals too).
            if (mv_widget *tip = tooltip_of(w); tip != nullptr && top_overlay() == nullptr) {
                show_tooltip(tip);
            }
        }
    }
    sync_a11y_focus();
}

void UiWindow::sync_a11y_focus() {
    if (a11y_tree == nullptr) {
        return;
    }
    mv_a11y_node *n = nullptr;
    mv_widget *top = top_overlay();
    if (top != nullptr && top->is_menu()) {
        n = top->a11y_focus_node();
    } else if (focus != nullptr) {
        n = focus->a11y_focus_node();
        for (mv_widget *a = focus->parent; a != nullptr; a = a->parent) {
            if (mv_a11y_node *d = a->a11y_active_descendant()) {
                n = d;
                break;
            }
        }
    }
    mv_a11y_tree_set_focus(a11y_tree, n != nullptr ? mv_a11y_node_get_id(n) : 0);
    a11y_dirty = true;
}

void UiWindow::widget_destroyed(mv_widget *w) {
    for (mv_widget *a = w->parent; a != nullptr; a = a->parent) {
        a->widget_forgotten(w);
    }
    toasts.erase(std::remove(toasts.begin(), toasts.end(), w), toasts.end());
    toast_forget(this, w);
    inspector_widget_gone(app, w);
    if (focus == w) {
        focus = nullptr;
        sync_a11y_focus();
    }
    if (hover == w) {
        hover = nullptr;
    }
    if (capture == w) {
        capture = nullptr;
    }
    if (tooltip_shown == w || tooltip_pending == w) {
        cancel_tooltip_timer();
        tooltip_shown = tooltip_shown == w ? nullptr : tooltip_shown;
        tooltip_pending = nullptr;
    }
    key_hooks.erase(std::remove(key_hooks.begin(), key_hooks.end(), w), key_hooks.end());
    if (drop_highlight == w) {
        drop_highlight = nullptr;
    }
    if (os_drop_widget == w) {
        os_drop_widget = nullptr;
        os_drop_answer = 0;
    }
    if (drag_press == w) {
        drag_press = nullptr;
    }
    overlays.erase(std::remove(overlays.begin(), overlays.end(), w), overlays.end());
    std::replace(focus_before_overlay.begin(), focus_before_overlay.end(), w, static_cast<mv_widget *>(nullptr));
}

void UiWindow::open_overlay(mv_widget *w) {
    if (std::find(overlays.begin(), overlays.end(), w) != overlays.end()) {
        return;
    }
    try {
        overlays.push_back(w);
        focus_before_overlay.push_back(focus);
    } catch (const std::bad_alloc &) {
        return;
    }
    if (hover != nullptr) {
        hover->on_hover(false);
        hover = nullptr;
    }
    request_layout();
    layout_now();
    w->invalidate();
}

void UiWindow::close_overlay(mv_widget *w) {
    auto it = std::find(overlays.begin(), overlays.end(), w);
    if (it == overlays.end()) {
        return;
    }
    const size_t index = static_cast<size_t>(it - overlays.begin());
    mv_widget *restore = index < focus_before_overlay.size() ? focus_before_overlay[index] : nullptr;
    w->invalidate();
    // Overlay areas (shadows, dimming) may reach beyond its frame.
    if (w->kind == MV_WIDGET_MODAL) {
        dim_pending = false;
        damage(mv_rect{0.0f, 0.0f, width, height});
    }
    overlays.erase(it);
    if (index < focus_before_overlay.size()) {
        focus_before_overlay.erase(focus_before_overlay.begin() + static_cast<std::ptrdiff_t>(index));
    }
    if (w->is_menu() && !menu_open()) {
        set_access_key_cues(alt_held, false);
    }
    if (w->kind == MV_WIDGET_MODAL || w->is_menu()) {
        if (restore != nullptr && (restore->can_focus() || restore->kind == MV_WIDGET_MENU_BAR)) {
            set_focus(restore, focus_visible);
        } else if (focus != nullptr && !focus->can_focus()) {
            set_focus(nullptr, false);
        }
    }
    sync_a11y_focus();
}

// ---- input --------------------------------------------------------------------

mv_widget *UiWindow::hit(mv_point p) {
    mv_widget *top = top_overlay();
    if (top == nullptr || top->kind != MV_WIDGET_MODAL) {
        for (auto it = toasts.rbegin(); it != toasts.rend(); ++it) {
            if (mv_widget *h = (*it)->hit_test(p)) {
                return h;
            }
        }
    }
    for (auto it = overlays.rbegin(); it != overlays.rend(); ++it) {
        mv_widget *o = *it;
        if (mv_widget *h = o->hit_test(p)) {
            return h;
        }
        if (o->kind == MV_WIDGET_MODAL) {
            return nullptr; // nothing under a dialog
        }
    }
    if (!root || p.y < titlebar_height()) {
        return nullptr;
    }
    return root->hit_test(p);
}

void UiWindow::handle_mouse_move(mv_point p) {
    int ch = -1;
    if (p.y < titlebar_height()) {
        for (int i = 0; i < 3; ++i) {
            if (contains(caption[i].rect, p)) {
                ch = i;
            }
        }
        if (chrome == MV_CHROME_MACOS && ch < 0) {
            // Traffic light symbols show while the pointer is over the group.
            const mv_rect group{8.0f, 0.0f, 64.0f, titlebar_height()};
            if (contains(group, p)) {
                ch = 3;
            }
        }
    }
    if (ch != caption_hover) {
        caption_hover = ch;
        damage(mv_rect{0.0f, 0.0f, width, titlebar_height()});
    }
    if (drag_mouse_move(p)) {
        return; // a widget drag
    }
    if (capture != nullptr) {
        MouseEvent e;
        e.pos = p;
        capture->on_mouse_drag(e);
        return;
    }
    mv_widget *h = hit(p);
    if (h != hover) {
        if (hover != nullptr) {
            hover->on_hover(false);
        }
        hover = h;
        if (hover != nullptr) {
            hover->on_hover(true);
        }
        hover_tooltip(h);
    }
    if (h != nullptr) {
        h->on_mouse_move(p);
    }
}

void UiWindow::handle_mouse_button(const mv_event_mouse &m) {
    MouseEvent e;
    e.pos = m.position;
    e.button = m.button;
    e.clicks = m.clicks;
    e.modifiers = m.modifiers;
    if (drag_mouse_button(m)) {
        return; // dropped (or still dragging)
    }
    if (!m.pressed) {
        if (capture != nullptr) {
            mv_widget *c = capture;
            capture = nullptr;
            c->on_mouse_up(e);
        }
        return;
    }
    focus_visible = false;
    alt_armed = false;
    set_access_key_cues(alt_held, false); // menus opened by mouse hide them
    hide_tooltip(); // a click dismisses a tooltip, as on every desktop
    if (mv_widget *top = top_overlay()) {
        if (top->hit_test(m.position) == nullptr) {
            if (top->kind != MV_WIDGET_MODAL) {
                top->close(); // a click outside dismisses a menu or popup
            }
            return;
        }
    }
    mv_widget *target = hit(m.position);
    if (target == nullptr) {
        return;
    }
    if (m.button == MV_MOUSE_RIGHT) {
        for (mv_widget *w = target; w != nullptr; w = w->parent) {
            if (w->context_menu != nullptr && w->is_enabled_in_tree()) {
                if (w->can_focus()) {
                    set_focus(w, false);
                }
                w->context_menu->open(&m.position);
                return;
            }
        }
    }
    // Focus the nearest focusable widget under the pointer.
    for (mv_widget *w = target; w != nullptr; w = w->parent) {
        if (w->can_focus()) {
            set_focus(w, false);
            break;
        }
    }
    if (focus != nullptr) {
        focus->invalidate(); // drop a keyboard focus ring
    }
    for (mv_widget *w = target; w != nullptr; w = w->parent) {
        if (!w->is_enabled_in_tree()) {
            break;
        }
        if (w->on_mouse_down(e)) {
            capture = w;
            break;
        }
    }
}

void UiWindow::handle_wheel(const mv_event_wheel &wheel) {
    const mv_point p = wheel.position;
    // The wheel goes to what is under the pointer: use the hovered widget.
    for (mv_widget *w = hover; w != nullptr; w = w->parent) {
        if (w->on_wheel(wheel, p)) {
            return;
        }
    }
}

// ---- access-key underlines --------------------------------------------------------

bool UiWindow::menu_open() const {
    return std::any_of(overlays.begin(), overlays.end(), [](const mv_widget *w) { return w->is_menu(); });
}

bool UiWindow::show_access_keys() const {
    return alt_held || keyboard_cues || mv_window_access_keys_always_underlined(window);
}

void UiWindow::set_access_key_cues(bool alt, bool cues) {
    const bool before = show_access_keys();
    alt_held = alt;
    keyboard_cues = cues;
    if (show_access_keys() == before) {
        return;
    }
    for (mv_widget *w : key_hooks) {
        if (w->kind == MV_WIDGET_MENU_BAR) {
            w->invalidate();
        }
    }
    for (mv_widget *w : overlays) {
        if (w->is_menu()) {
            w->invalidate();
        }
    }
}

// Underlines follow the keyboard: shown while Alt is held, and while a menu
// opened or driven from the keyboard stays open.
bool UiWindow::handle_key(const mv_event_key &k) {
    const bool is_alt = k.keycode == MV_KEY_LEFT_ALT || k.keycode == MV_KEY_RIGHT_ALT;
    const bool menus_before = menu_open();
    const bool handled = route_key(k);
    bool cues = keyboard_cues;
    if (handled && (menus_before || menu_open())) {
        cues = true;
    }
    if (!menu_open()) {
        cues = false;
    }
    set_access_key_cues(is_alt ? k.pressed : alt_held, cues);
    return handled;
}

bool UiWindow::route_key(const mv_event_key &k) {
    if (drag_key(k)) {
        return true; // carrying a drag, or Ctrl+Shift+D
    }
    const bool is_alt = k.keycode == MV_KEY_LEFT_ALT || k.keycode == MV_KEY_RIGHT_ALT;
    if (!k.pressed) {
        // Alt pressed and released with nothing in between: the menu bar.
        if (is_alt && alt_armed) {
            alt_armed = false;
            mv_widget *top = top_overlay();
            if (top == nullptr || top->kind != MV_WIDGET_MODAL) {
                const std::vector<mv_widget *> hooks = key_hooks;
                for (mv_widget *w : hooks) {
                    if (w->is_shown_in_tree() && w->is_enabled_in_tree() && w->on_alt_tap()) {
                        return true;
                    }
                }
            }
        }
        return false;
    }
    if (!is_alt) {
        alt_armed = false; // Alt+F, Alt+Tab...: not a tap
    } else if (!k.repeat) {
        alt_armed = (k.modifiers & (MV_MOD_SHIFT | MV_MOD_CTRL | MV_MOD_SUPER)) == 0U;
    }
    mv_widget *top = top_overlay();
    // Menus and open dropdowns take the keys first.
    if (top != nullptr && top->kind != MV_WIDGET_MODAL && top->on_key(k)) {
        return true;
    }
    if (focus != nullptr && focus->is_enabled_in_tree() && focus->on_key(k)) {
        return true;
    }
    // Then the focused widget's ancestors (Ctrl+Tab in a tab view).
    for (mv_widget *w = focus != nullptr ? focus->parent : nullptr; w != nullptr; w = w->parent) {
        if (w->is_enabled_in_tree() && w->on_ancestor_key(k)) {
            return true;
        }
    }
    const uint32_t mods = k.modifiers & (MV_MOD_SHIFT | MV_MOD_CTRL | MV_MOD_ALT | MV_MOD_SUPER);
    if (k.keycode == MV_KEY_ESCAPE && top != nullptr) {
        top->close();
        return true;
    }
    if (k.keycode == MV_KEY_ESCAPE && tooltip_shown != nullptr) {
        hide_tooltip(); // dismissable without moving focus (WCAG 1.4.13)
        return true;
    }
    if (k.keycode == MV_KEY_TAB && (mods & ~MV_MOD_SHIFT) == 0U) {
        focus_next((mods & MV_MOD_SHIFT) != 0U);
        return true;
    }
    if (k.keycode == MV_KEY_F10 && mods == MV_MOD_SHIFT) {
        for (mv_widget *w = focus; w != nullptr; w = w->parent) {
            if (w->context_menu != nullptr) {
                const mv_point at{w->frame.x + 4.0f, w->frame.y + w->frame.height};
                w->context_menu->open(&at);
                return true;
            }
        }
    }
    auto fire = [&](const std::vector<Shortcut> &list) {
        // Copy: a shortcut may add or remove shortcuts.
        const std::vector<Shortcut> copy = list;
        for (const Shortcut &s : copy) {
            if (s.key == k.keycode && s.modifiers == mods && s.fn != nullptr &&
                s.fn(static_cast<mv_ui_window *>(this), s.id, s.userdata)) {
                return true;
            }
        }
        return false;
    };
    if (top == nullptr || top->kind != MV_WIDGET_MODAL) {
        // Menu bars (F10, Alt+mnemonic) and menu item shortcuts.
        const std::vector<mv_widget *> hooks = key_hooks;
        for (mv_widget *w : hooks) {
            if (std::find(key_hooks.begin(), key_hooks.end(), w) != key_hooks.end() && w->is_enabled_in_tree() &&
                w->on_window_key(k)) {
                return true;
            }
        }
        if (fire(shortcuts) || fire(app.shortcuts)) {
            return true;
        }
    }
    return false;
}

// ---- tooltips -------------------------------------------------------------------

namespace {

constexpr uint32_t kTooltipDelayMs = 500;

void tooltip_due(mv_app *app, void *userdata) {
    (void)app;
    auto *self = static_cast<UiWindow *>(userdata);
    self->tooltip_timer = 0;
    mv_widget *tip = self->tooltip_pending;
    self->tooltip_pending = nullptr;
    if (tip != nullptr && !self->closed && self->top_overlay() == nullptr) {
        self->show_tooltip(tip);
        self->flush();
    }
}

} // namespace

mv_widget *UiWindow::tooltip_of(mv_widget *w) const {
    for (; w != nullptr; w = w->parent) {
        for (auto &c : w->children) {
            if (c->kind == MV_WIDGET_TOOLTIP && !c->text.empty()) {
                return c.get(); // disabled widgets keep theirs: it may say why
            }
        }
        if (w->overlay) {
            break; // nothing inside a menu or dialog inherits from outside it
        }
    }
    return nullptr;
}

void UiWindow::cancel_tooltip_timer() {
    if (tooltip_timer != 0) {
        mv_app_remove_timer(static_cast<mv_app *>(&app), tooltip_timer);
        tooltip_timer = 0;
    }
}

void UiWindow::hover_tooltip(mv_widget *hovered) {
    mv_widget *tip = tooltip_of(hovered);
    if (tip != nullptr && tip == tooltip_shown) {
        return; // still over the same widget
    }
    if (tooltip_shown != nullptr && (focus_visible && tooltip_of(focus) == tooltip_shown)) {
        // The keyboard's tooltip stays until focus moves or Escape.
    } else if (tooltip_shown != nullptr) {
        hide_tooltip();
    }
    if (tip == tooltip_pending) {
        return;
    }
    cancel_tooltip_timer();
    tooltip_pending = nullptr;
    if (tip == nullptr || top_overlay() != nullptr) {
        return;
    }
    // One timer, only after the pointer comes to rest on a widget that has
    // a tooltip: nothing runs while the app is idle.
    if (mv_app_add_timer(static_cast<mv_app *>(&app), kTooltipDelayMs, 0, tooltip_due, this, &tooltip_timer) ==
        MV_OK) {
        tooltip_pending = tip;
    }
}

void UiWindow::show_tooltip(mv_widget *tip) {
    cancel_tooltip_timer();
    tooltip_pending = nullptr;
    if (tooltip_shown == tip) {
        return;
    }
    if (tooltip_shown != nullptr) {
        tooltip_shown->close();
    }
    tooltip_shown = tip->open(nullptr) ? tip : nullptr;
}

void UiWindow::hide_tooltip() {
    cancel_tooltip_timer();
    tooltip_pending = nullptr;
    if (tooltip_shown != nullptr) {
        mv_widget *tip = tooltip_shown;
        tooltip_shown = nullptr;
        tip->close();
    }
}

bool UiWindow::handle_event(const mv_event &ev) {
    if (closed && ev.type != MV_EVENT_CLOSE_REQUESTED) {
        return false;
    }
    bool handled = false;
    bool input = false;
    if (input_blocked > 0) {
        switch (ev.type) {
        case MV_EVENT_MOUSE_MOVE:
        case MV_EVENT_MOUSE_BUTTON:
        case MV_EVENT_MOUSE_WHEEL:
        case MV_EVENT_KEY:
        case MV_EVENT_TEXT_INPUT:
        case MV_EVENT_IME_COMPOSITION:
            return false; // a built-in dialog owned by this window is open
        default: break;
        }
    }
    switch (ev.type) {
    case MV_EVENT_RESIZE: {
        width = static_cast<float>(ev.data.resize.width);
        height = static_cast<float>(ev.data.resize.height);
        mv_surface_desc s{};
        s.struct_size = sizeof(s);
        mv_window_get_surface(window, &s);
        mv_canvas_resize(canvas, &s);
        if (dim_pending) { // the canvas lost its pixels: nothing to dim in place
            dim_pending = false;
            damage(mv_rect{0.0f, 0.0f, width, height});
        }
        layout_chrome();
        request_layout();
        damage(mv_rect{0.0f, 0.0f, width, height});
        break;
    }
    case MV_EVENT_DPI_CHANGED: {
        scale = ev.data.dpi.scale;
        mv_surface_desc s{};
        s.struct_size = sizeof(s);
        mv_window_get_surface(window, &s);
        mv_canvas_resize(canvas, &s);
        mv_a11y_tree_set_scale(a11y_tree, scale);
        dim_pending = false;
        damage(mv_rect{0.0f, 0.0f, width, height});
        break;
    }
    case MV_EVENT_PAINT:
        paint(ev.data.paint.damage);
        return true;
    case MV_EVENT_FOCUS:
        active = ev.data.focus.focused;
        mv_a11y_tree_set_window_focused(a11y_tree, active);
        damage(mv_rect{0.0f, 0.0f, width, titlebar_height()});
        if (focus != nullptr) {
            focus->invalidate(); // caret and focus ring follow window activation
        }
        if (!active) {
            hide_tooltip();
            alt_armed = false;
            set_access_key_cues(false, keyboard_cues); // Alt+Tab: Alt up goes elsewhere
            if (mv_widget *top = top_overlay(); top != nullptr && top->kind != MV_WIDGET_MODAL) {
                top->close();
            }
            app.trim_soon();
        }
        break;
    case MV_EVENT_WINDOW_STATE:
        maximized = ev.data.state.maximized;
        layout_chrome();
        damage(mv_rect{0.0f, 0.0f, width, titlebar_height()});
        if (ev.data.state.minimized) {
            app.trim_soon();
        }
        break;
    case MV_EVENT_MOVE:
        update_a11y_window_bounds();
        break;
    case MV_EVENT_MOUSE_MOVE:
        input = true;
        handle_mouse_move(ev.data.mouse.position);
        break;
    case MV_EVENT_MOUSE_LEAVE:
        if (tooltip_pending != nullptr || (tooltip_shown != nullptr && !focus_visible)) {
            hide_tooltip();
        }
        if (hover != nullptr) {
            hover->on_hover(false);
            hover = nullptr;
        }
        if (caption_hover != -1) {
            caption_hover = -1;
            damage(mv_rect{0.0f, 0.0f, width, titlebar_height()});
        }
        break;
    case MV_EVENT_MOUSE_BUTTON:
        input = true;
        if (!(ev.data.mouse.pressed && inspector_pick(this, ev.data.mouse.position))) {
            handle_mouse_button(ev.data.mouse);
        }
        handled = true;
        break;
    case MV_EVENT_MOUSE_WHEEL:
        input = true;
        handle_wheel(ev.data.wheel);
        handled = true;
        break;
    case MV_EVENT_KEY:
        input = true;
        handled = inspector_key(this, ev.data.key) || handle_key(ev.data.key);
        break;
    case MV_EVENT_TEXT_INPUT:
        input = true;
        if (focus != nullptr && focus->is_enabled_in_tree()) {
            handled = focus->on_text(ev.data.text.utf8);
        }
        break;
    case MV_EVENT_IME_COMPOSITION:
        input = true;
        if (focus != nullptr) {
            focus->on_composition();
            handled = true;
        }
        break;
    case MV_EVENT_CLOSE_REQUESTED:
        close_requested(); // pop-outs dock first
        destroy_resources();
        return true;
    case MV_EVENT_DRAG_ENTER:
    case MV_EVENT_DRAG_OVER:
    case MV_EVENT_DRAG_LEAVE:
    case MV_EVENT_DROP:
    case MV_EVENT_DRAG_FINISHED:
        handled = handle_drag_event(ev);
        break;
    default:
        break;
    }
    if (input) {
        stats.last_input_ns = now_ns();
    }
    flush();
    return handled;
}

// ---- accessibility --------------------------------------------------------------

void UiWindow::register_node(mv_widget *w, mv_a11y_node *n) {
    if (n == nullptr) {
        return;
    }
    try {
        node_owner[mv_a11y_node_get_id(n)] = w;
    } catch (const std::bad_alloc &) {
    }
    a11y_dirty = true;
}

void UiWindow::unregister_node(mv_a11y_node *n) {
    if (n != nullptr) {
        node_owner.erase(mv_a11y_node_get_id(n));
    }
}

void UiWindow::process_a11y_actions() {
    std::vector<A11yAction> actions;
    {
        std::lock_guard<std::mutex> lock(a11y_mutex);
        actions.swap(a11y_queue);
    }
    for (const A11yAction &a : actions) {
        bool caption_hit = false;
        for (const CaptionButton &b : caption) {
            if (b.a11y != nullptr && mv_a11y_node_get_id(b.a11y) == a.target && a.action == MV_A11Y_ACTION_CLICK) {
                caption_hit = true;
                if (b.region == MV_HIT_MINIMIZE) {
                    mv_window_minimize(window);
                } else if (b.region == MV_HIT_MAXIMIZE) {
                    if (mv_window_is_maximized(window)) {
                        mv_window_restore(window);
                    } else {
                        mv_window_maximize(window);
                    }
                } else {
                    mv_window_request_close(window);
                }
            }
        }
        if (caption_hit) {
            continue;
        }
        auto it = node_owner.find(a.target);
        if (it != node_owner.end() && it->second != nullptr) {
            it->second->on_a11y_action(a);
        }
    }
    if (!actions.empty()) {
        flush();
    }
}

void UiWindow::update_a11y_window_bounds() {
    mv_irect client{};
    mv_irect frame{};
    if (a11y_tree != nullptr && mv_window_get_screen_bounds(window, &client, &frame) == MV_OK) {
        const auto to_rect = [](const mv_irect &r) {
            return mv_rect{static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.width),
                           static_cast<float>(r.height)};
        };
        const mv_rect outer = to_rect(frame);
        const mv_rect inner = to_rect(client);
        mv_a11y_tree_set_window_bounds(a11y_tree, &outer, &inner);
        a11y_dirty = true;
    }
}

void UiWindow::publish_a11y() {
    if (a11y_tree != nullptr && (a11y_dirty || mv_a11y_tree_pending_count(a11y_tree) > 0)) {
        a11y_dirty = false;
        mv_a11y_tree_publish(a11y_tree);
    }
}

} // namespace miyov::ui

using miyov::ui::App;
using miyov::ui::UiWindow;

extern "C" {

mv_result mv_ui_window_create(mv_app *app, const mv_ui_window_desc *desc, mv_ui_window **out_window) {
    if (out_window != nullptr) {
        *out_window = nullptr;
    }
    mv_ui_window_desc given;
    if (!miyov::abi::read(desc, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    desc = &given;
    if (app == nullptr || out_window == nullptr ||
        desc->width <= 0 || desc->height <= 0) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    std::unique_ptr<mv_ui_window> w;
    try {
        w = std::make_unique<mv_ui_window>(*app);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    mv_result r = MV_OK;
    try {
        r = w->init(*desc);
    } catch (const std::bad_alloc &) {
        r = MV_ERROR_OUT_OF_MEMORY;
    }
    if (r != MV_OK) {
        return r;
    }
    try {
        app->windows.push_back(std::move(w));
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    *out_window = app->windows.back().get();
    miyov::ui::startup_mark("mv_ui_window_create done (the app builds its widgets next)");
    return MV_OK;
}

void mv_ui_window_destroy(mv_ui_window *window) {
    if (window == nullptr) {
        return;
    }
    App &app = window->app;
    window->close_requested(); // pop-outs in it go home, its own pop-outs too
    auto it = std::find_if(app.windows.begin(), app.windows.end(),
                           [window](const std::unique_ptr<mv_ui_window> &p) { return p.get() == window; });
    if (it != app.windows.end()) {
        std::unique_ptr<mv_ui_window> owned = std::move(*it);
        app.windows.erase(it);
    }
}

mv_result mv_ui_window_show(mv_ui_window *window) { return window != nullptr ? window->show() : MV_ERROR_INVALID_ARGUMENT; }

mv_app *mv_ui_window_app(const mv_ui_window *window) {
    return window != nullptr ? static_cast<mv_app *>(&window->app) : nullptr;
}

mv_widget *mv_ui_window_root(mv_ui_window *window) { return window != nullptr ? window->root.get() : nullptr; }

mv_result mv_ui_window_set_chrome(mv_ui_window *window, uint32_t chrome) {
    return window != nullptr ? window->set_chrome(chrome) : MV_ERROR_INVALID_ARGUMENT;
}

uint32_t mv_ui_window_get_chrome(const mv_ui_window *window) {
    return window != nullptr ? window->chrome : static_cast<uint32_t>(MV_CHROME_NATIVE);
}

mv_result mv_ui_window_set_title(mv_ui_window *window, const char *title_utf8) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    try {
        window->title = miyov::ui::utf8_copy(title_utf8);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    mv_window_set_title(window->window, window->title.c_str());
    mv_a11y_node_set_label(mv_a11y_tree_root(window->a11y_tree), window->title.c_str());
    window->a11y_dirty = true;
    window->damage(mv_rect{0.0f, 0.0f, window->width, window->titlebar_height()});
    window->flush();
    return MV_OK;
}

const char *mv_ui_window_theme(const mv_ui_window *window) {
    return window != nullptr ? window->theme.name.c_str() : "";
}

mv_widget *mv_ui_window_get_focus(const mv_ui_window *window) { return window != nullptr ? window->focus : nullptr; }

mv_result mv_ui_window_focus_next(mv_ui_window *window, bool backward) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    window->focus_next(backward);
    window->flush();
    return MV_OK;
}

mv_result mv_ui_window_add_shortcut(mv_ui_window *window, uint32_t key, uint32_t modifiers, mv_shortcut_fn callback,
                                    void *userdata, uint32_t *out_shortcut_id) {
    if (window == nullptr || callback == nullptr || key == MV_KEY_UNKNOWN) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    try {
        const uint32_t id = window->next_shortcut_id++;
        window->shortcuts.push_back(miyov::ui::Shortcut{id, key, modifiers, callback, userdata});
        if (out_shortcut_id != nullptr) {
            *out_shortcut_id = id;
        }
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_result mv_ui_window_remove_shortcut(mv_ui_window *window, uint32_t shortcut_id) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    auto it = std::find_if(window->shortcuts.begin(), window->shortcuts.end(),
                           [shortcut_id](const miyov::ui::Shortcut &s) { return s.id == shortcut_id; });
    if (it == window->shortcuts.end()) {
        return MV_ERROR_NOT_FOUND;
    }
    window->shortcuts.erase(it);
    return MV_OK;
}

bool mv_ui_window_dispatch_event(mv_ui_window *window, const mv_event *event) {
    mv_event ev;
    if (window == nullptr || !miyov::abi::read(event, ev)) {
        return false;
    }
    ev.window = window->window;
    return window->handle_event(ev);
}

mv_result mv_ui_window_update(mv_ui_window *window) {
    if (window == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (window->closed) {
        return MV_ERROR_INVALID_STATE;
    }
    window->process_a11y_actions();
    if (window->layout_dirty) {
        window->layout_now();
    }
    // Damage already handed to the OS is painted now too (the OS paint that
    // follows later finds nothing new to draw and repeats it cheaply).
    window->pending_damage = miyov::ui::unite(window->pending_damage, window->flushed_damage);
    if (!miyov::ui::empty(window->pending_damage) || window->dim_pending) {
        window->paint(mv_irect{0, 0, 0, 0}); // paints the pending damage
    }
    window->publish_a11y();
    return MV_OK;
}

mv_result mv_ui_window_get_frame_stats(const mv_ui_window *window, mv_ui_frame_stats *out_stats) {
    if (window == nullptr || !miyov::abi::write(out_stats, window->stats)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return MV_OK;
}

void mv_ui_window_reset_frame_stats(mv_ui_window *window) {
    if (window != nullptr) {
        window->stats.worst_frame_ms = 0.0;
    }
}

mv_window *mv_ui_window_native(const mv_ui_window *window) { return window != nullptr ? window->window : nullptr; }

mv_canvas *mv_ui_window_canvas(const mv_ui_window *window) { return window != nullptr ? window->canvas : nullptr; }

mv_a11y_tree *mv_ui_window_a11y_tree(const mv_ui_window *window) {
    return window != nullptr ? window->a11y_tree : nullptr;
}

} // extern "C"
