// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Phase 6 for `import miyov`: widget pack 2, animations and transitions,
// theming, reactive values and model/view binding, localization, printing
// and the widget inspector. Included by miyov_module.cpp inside its
// anonymous namespace (it uses App, Window, Widget, Callback and the
// helpers there). Built on the public C11 headers only.
//
// GIL rules as in miyov_module.cpp: calls that lay out, paint or run
// animations release the GIL (advance_animations, print, print_preview,
// inspector_open); C callbacks (animation updates, model changes, value
// changes, page drawing, print results) take it back.

// ---- conversions -----------------------------------------------------------------------

mv_color to_color(nb::handle h) {
    if (nb::isinstance<nb::str>(h)) {
        const std::string s = nb::cast<std::string>(h);
        const size_t start = !s.empty() && s[0] == '#' ? 1 : 0;
        const size_t n = s.size() - start;
        if (n != 6 && n != 8) {
            throw nb::value_error("color: expected '#rrggbb' or '#rrggbbaa'");
        }
        uint32_t v = 0;
        for (size_t i = start; i < s.size(); ++i) {
            const char c = s[i];
            uint32_t d = 0;
            if (c >= '0' && c <= '9') {
                d = static_cast<uint32_t>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                d = static_cast<uint32_t>(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                d = static_cast<uint32_t>(c - 'A' + 10);
            } else {
                throw nb::value_error("color: bad hex digit");
            }
            v = (v << 4U) | d;
        }
        if (n == 6) {
            v = (v << 8U) | 0xFFU;
        }
        return mv_color{static_cast<float>((v >> 24U) & 0xFFU) / 255.0f, static_cast<float>((v >> 16U) & 0xFFU) / 255.0f,
                        static_cast<float>((v >> 8U) & 0xFFU) / 255.0f, static_cast<float>(v & 0xFFU) / 255.0f};
    }
    const std::vector<float> c = nb::cast<std::vector<float>>(h);
    if (c.size() != 3 && c.size() != 4) {
        throw nb::value_error("color: expected (r, g, b) or (r, g, b, a) in 0..1, or '#rrggbb'");
    }
    return mv_color{c[0], c[1], c[2], c.size() == 4 ? c[3] : 1.0f};
}

std::tuple<float, float, float, float> from_color(mv_color c) { return std::make_tuple(c.r, c.g, c.b, c.a); }

// Days since 1970-01-01 <-> (year, month, day), proleptic Gregorian.
int64_t days_from_date(int64_t y, int64_t m, int64_t d) {
    y -= m <= 2 ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

std::tuple<int64_t, int64_t, int64_t> date_from_days(int64_t z) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t d = doy - (153 * mp + 2) / 5 + 1;
    const int64_t m = mp + (mp < 10 ? 3 : -9);
    return std::make_tuple(yoe + era * 400 + (m <= 2 ? 1 : 0), m, d);
}

const char *opt_c(const std::optional<std::string> &s) { return s ? s->c_str() : nullptr; }

// ---- Value: a reactive number or text (mv_signal) ----------------------------------------

class Value {
  public:
    Value(nb::object app_obj, nb::handle initial) : app_obj_(std::move(app_obj)), app_(nb::cast<App *>(app_obj_)) {
        if (nb::isinstance<nb::str>(initial)) {
            const std::string s = nb::cast<std::string>(initial);
            check(mv_signal_create_text(app_->get(), s.c_str(), &sig_), "mv_signal_create_text");
        } else {
            check(mv_signal_create_number(app_->get(), nb::cast<double>(initial), &sig_), "mv_signal_create_number");
        }
    }
    ~Value() { destroy(); }
    Value(const Value &) = delete;
    Value &operator=(const Value &) = delete;

    mv_signal *get() const {
        if (sig_ == nullptr || !app_obj_.is_valid() || !app_->alive()) {
            throw std::runtime_error("this value was destroyed");
        }
        return sig_;
    }
    App *app() const { return app_; }
    bool is_text() const { return mv_signal_get_kind(get()) == MV_SIGNAL_TEXT; }
    nb::object read() const {
        mv_signal *s = get();
        if (mv_signal_get_kind(s) == MV_SIGNAL_TEXT) {
            return nb::str(read_text([&](char *b, size_t n) { return mv_signal_get_text(s, b, n); }).c_str());
        }
        return nb::float_(mv_signal_get_number(s));
    }
    void write(nb::handle v) {
        mv_signal *s = get();
        if (mv_signal_get_kind(s) == MV_SIGNAL_TEXT) {
            const std::string t = nb::cast<std::string>(nb::str(v));
            check(mv_signal_set_text(s, t.c_str()), "mv_signal_set_text");
        } else {
            check(mv_signal_set_number(s, nb::cast<double>(v)), "mv_signal_set_number");
        }
        app_->raise_pending();
    }
    void destroy() {
        if (sig_ != nullptr && app_obj_.is_valid() && app_->alive()) {
            mv_signal_destroy(sig_);
        }
        sig_ = nullptr;
    }
    int traverse(visitproc visit, void *arg) const {
        Py_VISIT(app_obj_.ptr());
        return 0;
    }
    void clear() {
        destroy();
        app_obj_.reset();
    }

  private:
    nb::object app_obj_;
    App *app_;
    mv_signal *sig_ = nullptr;
};

void value_trampoline(mv_signal *, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    call_python(cb, [&] { cb->fn(); });
}

// ---- Model -------------------------------------------------------------------------------

class Model {
  public:
    Model(nb::object app_obj, const std::vector<std::string> &columns)
        : app_obj_(std::move(app_obj)), app_(nb::cast<App *>(app_obj_)) {
        if (columns.empty()) {
            throw nb::value_error("Model: give at least one column title");
        }
        check(mv_model_create(app_->get(), static_cast<uint32_t>(columns.size()), &m_), "mv_model_create");
        for (size_t i = 0; i < columns.size(); ++i) {
            mv_model_set_column_title(m_, static_cast<uint32_t>(i), columns[i].c_str());
        }
    }
    ~Model() { destroy(); }
    Model(const Model &) = delete;
    Model &operator=(const Model &) = delete;

    mv_model *get() const {
        if (m_ == nullptr || !app_obj_.is_valid() || !app_->alive()) {
            throw std::runtime_error("this model was destroyed");
        }
        return m_;
    }
    App *app() const { return app_; }
    void destroy() {
        if (m_ != nullptr && app_obj_.is_valid() && app_->alive()) {
            mv_model_destroy(m_);
        }
        m_ = nullptr;
    }
    int traverse(visitproc visit, void *arg) const {
        Py_VISIT(app_obj_.ptr());
        return 0;
    }
    void clear() {
        destroy();
        app_obj_.reset();
    }

    uint32_t insert(const std::vector<std::string> &cells, uint32_t parent, int64_t index) {
        std::vector<const char *> ptrs;
        for (const std::string &c : cells) {
            ptrs.push_back(c.c_str());
        }
        uint32_t id = 0;
        check(mv_model_insert_row(get(), parent, index < 0 ? SIZE_MAX : static_cast<size_t>(index),
                                  ptrs.empty() ? nullptr : ptrs.data(), static_cast<uint32_t>(ptrs.size()), &id),
              "mv_model_insert_row");
        app_->raise_pending();
        return id;
    }
    std::string cell(uint32_t row, uint32_t column) const {
        mv_model *m = get();
        if (!mv_model_contains(m, row)) {
            throw nb::key_error("no such row");
        }
        return read_text([&](char *b, size_t n) { return mv_model_get_cell(m, row, column, b, n); });
    }
    std::vector<std::string> row(uint32_t id) const {
        std::vector<std::string> out;
        for (uint32_t c = 0; c < mv_model_column_count(get()); ++c) {
            out.push_back(cell(id, c));
        }
        return out;
    }
    std::vector<uint32_t> children(uint32_t parent) const {
        mv_model *m = get();
        std::vector<uint32_t> out;
        for (size_t i = 0; i < mv_model_child_count(m, parent); ++i) {
            out.push_back(mv_model_child_at(m, parent, i));
        }
        return out;
    }
    std::vector<uint32_t> visible() const {
        mv_model *m = get();
        std::vector<uint32_t> out;
        for (size_t i = 0; i < mv_model_visible_count(m); ++i) {
            out.push_back(mv_model_visible_at(m, i));
        }
        return out;
    }

  private:
    nb::object app_obj_;
    App *app_;
    mv_model *m_ = nullptr;
};

void model_trampoline(mv_model *, uint32_t change, uint32_t row, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    call_python(cb, [&] { cb->fn(change, row); });
}

// ---- Style -------------------------------------------------------------------------------

class Style {
  public:
    Style(nb::object app_obj, mv_style *s, std::string name)
        : app_obj_(std::move(app_obj)), app_(nb::cast<App *>(app_obj_)), s_(s), name_(std::move(name)) {}
    mv_style *get() const {
        if (!app_obj_.is_valid() || !app_->alive()) {
            throw std::runtime_error("the App was destroyed");
        }
        return s_;
    }
    const std::string &name() const { return name_; }
    int traverse(visitproc visit, void *arg) const {
        Py_VISIT(app_obj_.ptr());
        return 0;
    }
    void clear() { app_obj_.reset(); }

  private:
    nb::object app_obj_;
    App *app_;
    mv_style *s_;
    std::string name_;
};

// ---- PageCanvas: what draw_page(page, info) draws on ------------------------------------

class PageCanvas {
  public:
    PageCanvas(mv_canvas *c, mv_text_context *t, float scale) : canvas_(c), text_(t), scale_(scale) {}
    ~PageCanvas() { drop_fonts(); }
    PageCanvas(const PageCanvas &) = delete;
    PageCanvas &operator=(const PageCanvas &) = delete;

    void end() {
        drop_fonts();
        canvas_ = nullptr;
    }
    mv_canvas *get() const {
        if (canvas_ == nullptr) {
            throw std::runtime_error("a page can only be drawn during its draw_page call");
        }
        return canvas_;
    }
    void fill_rect(float x, float y, float w, float h, nb::handle color) {
        const mv_rect r{x, y, w, h};
        check(mv_canvas_fill_rect(get(), &r, to_color(color)), "fill_rect");
    }
    void fill_rounded_rect(float x, float y, float w, float h, float radius, nb::handle color) {
        const mv_rect r{x, y, w, h};
        mv_corner_radii radii{};
        radii.top_left = radius;
        radii.top_right = radius;
        radii.bottom_right = radius;
        radii.bottom_left = radius;
        check(mv_canvas_fill_rounded_rect(get(), &r, &radii, to_color(color)), "fill_rounded_rect");
    }
    // Draws `text` with its top-left at (x, y); wraps at max_width > 0.
    // Returns (width, height) of the text drawn.
    std::pair<float, float> draw_text(const std::string &text, float x, float y, float size, nb::handle color,
                                      const std::string &family, uint32_t weight, float max_width) {
        mv_canvas *c = get();
        mv_font *font = font_for(family, size, weight);
        mv_text_layout_desc ld{};
        ld.struct_size = sizeof(ld);
        ld.utf8 = text.c_str();
        ld.utf8_length = text.size();
        ld.font = font;
        ld.max_width = max_width;
        mv_text_layout *layout = nullptr;
        check(mv_text_layout_create(text_, &ld, &layout), "mv_text_layout_create");
        mv_text_metrics tm{};
        mv_text_layout_get_metrics(layout, &tm);
        GlyphSink sink{c, to_color(color)};
        const mv_result r = mv_text_layout_draw(layout, mv_point{x, y}, scale_, nullptr, glyph_batch, &sink);
        mv_text_layout_destroy(layout);
        check(r, "mv_text_layout_draw");
        return {tm.width, tm.height};
    }
    std::pair<float, float> measure_text(const std::string &text, float size, const std::string &family,
                                         uint32_t weight, float max_width) {
        get();
        mv_font *font = font_for(family, size, weight);
        mv_text_layout_desc ld{};
        ld.struct_size = sizeof(ld);
        ld.utf8 = text.c_str();
        ld.utf8_length = text.size();
        ld.font = font;
        ld.max_width = max_width;
        mv_text_layout *layout = nullptr;
        check(mv_text_layout_create(text_, &ld, &layout), "mv_text_layout_create");
        mv_text_metrics tm{};
        mv_text_layout_get_metrics(layout, &tm);
        mv_text_layout_destroy(layout);
        return {tm.width, tm.height};
    }

  private:
    struct GlyphSink {
        mv_canvas *canvas;
        mv_color color;
    };
    static void glyph_batch(const mv_image_view *atlas, const mv_image_quad *quads, size_t count, void *userdata) {
        auto *s = static_cast<GlyphSink *>(userdata);
        mv_canvas_draw_image_quads(s->canvas, atlas, quads, count, s->color);
    }
    mv_font *font_for(const std::string &family, float size, uint32_t weight) {
        const std::string key = family + "\x1F" + std::to_string(size) + "\x1F" + std::to_string(weight);
        for (auto &f : fonts_) {
            if (f.first == key) {
                return f.second;
            }
        }
        mv_font_desc fd{};
        fd.struct_size = sizeof(fd);
        fd.family = family.empty() ? nullptr : family.c_str();
        fd.size = size;
        fd.weight = weight;
        mv_font *font = nullptr;
        check(mv_font_create(text_, &fd, &font), "mv_font_create");
        fonts_.emplace_back(key, font);
        return font;
    }
    void drop_fonts() {
        for (auto &f : fonts_) {
            mv_font_destroy(f.second);
        }
        fonts_.clear();
    }

    mv_canvas *canvas_;
    mv_text_context *text_;
    float scale_;
    std::vector<std::pair<std::string, mv_font *>> fonts_;
};

// Callback::fn = draw_page(page, info) -> bool | None; fn2 = on_done(status) or None.
bool print_page_trampoline(mv_canvas *canvas, const mv_print_page_info *info, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    bool ok = false;
    call_python(cb, [&] {
        nb::dict d;
        d["page"] = info->page;
        d["page_count"] = info->page_count;
        d["width"] = info->width;
        d["height"] = info->height;
        d["scale"] = info->scale;
        d["content"] = std::make_tuple(info->content.x, info->content.y, info->content.width, info->content.height);
        d["preview"] = info->preview;
        nb::object page = nb::cast(new PageCanvas(canvas, info->text, info->scale), nb::rv_policy::take_ownership);
        nb::object r;
        try {
            r = cb->fn(page, d);
        } catch (...) {
            nb::cast<PageCanvas &>(page).end();
            throw;
        }
        nb::cast<PageCanvas &>(page).end();
        ok = r.is_none() || nb::cast<bool>(r);
    });
    return ok;
}

void print_done_trampoline(mv_app *, mv_result status, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    if (!cb->fn2.is_valid() || cb->fn2.is_none()) {
        return;
    }
    call_python(cb, [&] { cb->fn2(static_cast<int32_t>(status)); });
}

struct PrintArgs {
    std::string title;
    std::string output;
    std::string printer;
    mv_ui_print_desc desc{};
    mv_print_job_desc job{};
};

void fill_print(PrintArgs &a, App &app, nb::object draw_page, uint32_t pages, const std::string &title,
                std::optional<std::string> output_file, std::optional<std::string> printer, nb::object on_done,
                float dpi, uint32_t copies, bool landscape, bool grayscale, float margin_mm) {
    if (!PyCallable_Check(draw_page.ptr())) {
        throw nb::type_error("draw_page must be callable");
    }
    a.title = title;
    a.output = output_file.value_or("");
    a.printer = printer.value_or("");
    Callback *cb = app.keep(std::move(draw_page));
    cb->fn2 = std::move(on_done);
    mv_ui_print_desc &d = a.desc;
    d.struct_size = sizeof(d);
    d.title = a.title.c_str();
    d.page_count = pages;
    d.draw_page = print_page_trampoline;
    d.userdata = cb;
    d.on_done = print_done_trampoline;
    d.margin_mm = margin_mm;
    a.job.struct_size = sizeof(a.job);
    d.job = &a.job;
    a.job.title = d.title;
    a.job.output_file = a.output.empty() ? nullptr : a.output.c_str();
    a.job.printer = a.printer.empty() ? nullptr : a.printer.c_str();
    a.job.dpi = dpi;
    a.job.copies = copies;
    a.job.flags = (landscape ? static_cast<uint32_t>(MV_PRINT_LANDSCAPE) : 0U) |
                  (grayscale ? static_cast<uint32_t>(MV_PRINT_GRAYSCALE) : 0U);
}

// ---- animations --------------------------------------------------------------------------

// Callback::fn = on_update(value) or None; fn2 = on_finish(value) or None.
void anim_update_trampoline(mv_app *, uint32_t, double v, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    if (!cb->fn.is_valid() || cb->fn.is_none()) {
        return;
    }
    call_python(cb, [&] { cb->fn(v); });
}

void anim_finish_trampoline(mv_app *, uint32_t, double v, void *userdata) {
    auto *cb = static_cast<Callback *>(userdata);
    if (!cb->fn2.is_valid() || cb->fn2.is_none()) {
        return;
    }
    call_python(cb, [&] { cb->fn2(v); });
}

nb::dict stats_dict(const mv_app *a) {
    mv_app_stats s{};
    s.struct_size = sizeof(s);
    check(mv_app_get_stats(a, &s), "mv_app_get_stats");
    nb::dict d;
    d["windows"] = s.windows;
    d["timers"] = s.timers;
    d["animations"] = s.animations;
    d["signals"] = s.signals;
    d["models"] = s.models;
    d["animation_frames"] = s.animation_frames;
    return d;
}

// ---- registration ---------------------------------------------------------------------------

void register_phase6(nb::module_ &mod, nb::class_<App> &app_cls, nb::class_<Window> &win_cls,
                     nb::class_<Widget> &widget_cls) {
    (void)win_cls;
    // Constants.
    nb::module_ kind = nb::borrow<nb::module_>(mod.attr("Kind"));
    const std::pair<const char *, uint32_t> kinds[] = {
        {"TOOLBAR", MV_WIDGET_TOOLBAR},   {"STATUS_BAR", MV_WIDGET_STATUS_BAR}, {"GROUP_BOX", MV_WIDGET_GROUP_BOX},
        {"CARD", MV_WIDGET_CARD},         {"EXPANDER", MV_WIDGET_EXPANDER},     {"ACCORDION", MV_WIDGET_ACCORDION},
        {"HYPERLINK", MV_WIDGET_HYPERLINK}, {"SPINNER", MV_WIDGET_SPINNER},     {"TOAST", MV_WIDGET_TOAST},
        {"SEPARATOR", MV_WIDGET_SEPARATOR}, {"COMBO_BOX", MV_WIDGET_COMBO_BOX}, {"CALENDAR", MV_WIDGET_CALENDAR},
    };
    for (const auto &k : kinds) {
        kind.attr(k.first) = k.second;
    }
    nb::module_ sig = nb::borrow<nb::module_>(mod.attr("WidgetEvent"));
    sig.attr("SELECT") = static_cast<uint32_t>(MV_WIDGET_EVENT_SELECT);
    nb::module_ role = nb::borrow<nb::module_>(mod.attr("Role"));
    const std::pair<const char *, uint32_t> roles[] = {
        {"TOOLBAR", MV_A11Y_ROLE_TOOLBAR},     {"STATUS", MV_A11Y_ROLE_STATUS},
        {"LINK", MV_A11Y_ROLE_LINK},           {"ALERT", MV_A11Y_ROLE_ALERT},
        {"SEPARATOR", MV_A11Y_ROLE_SEPARATOR}, {"HEADING", MV_A11Y_ROLE_HEADING},
        {"LIST_BOX", MV_A11Y_ROLE_LIST_BOX},   {"LIST_BOX_OPTION", MV_A11Y_ROLE_LIST_BOX_OPTION},
        {"MENU_ITEM_CHECKBOX", MV_A11Y_ROLE_MENU_ITEM_CHECKBOX},
    };
    for (const auto &r : roles) {
        role.attr(r.first) = r.second;
    }
    nb::borrow<nb::module_>(mod.attr("State")).attr("BUSY") = static_cast<uint32_t>(MV_A11Y_STATE_BUSY);

    auto prop = mod.def_submodule("Prop", "Bindable widget properties (enum mv_widget_property).");
    prop.attr("TEXT") = static_cast<uint32_t>(MV_WIDGET_PROP_TEXT);
    prop.attr("VALUE") = static_cast<uint32_t>(MV_WIDGET_PROP_VALUE);
    prop.attr("ENABLED") = static_cast<uint32_t>(MV_WIDGET_PROP_ENABLED);
    prop.attr("VISIBLE") = static_cast<uint32_t>(MV_WIDGET_PROP_VISIBLE);
    prop.attr("OPACITY") = static_cast<uint32_t>(MV_WIDGET_PROP_OPACITY);

    auto ease = mod.def_submodule("Easing", "Easing curves (enum mv_easing).");
    const std::pair<const char *, uint32_t> eases[] = {
        {"LINEAR", MV_EASE_LINEAR},   {"IN", MV_EASE_IN},           {"OUT", MV_EASE_OUT},
        {"IN_OUT", MV_EASE_IN_OUT},   {"STANDARD", MV_EASE_STANDARD}, {"OUT_BACK", MV_EASE_OUT_BACK},
        {"SPRING", MV_EASE_SPRING},
    };
    for (const auto &e : eases) {
        ease.attr(e.first) = e.second;
    }
    auto anim = mod.def_submodule("Animate", "What Widget.animate drives (enum mv_animation_property).");
    anim.attr("OPACITY") = static_cast<uint32_t>(MV_ANIMATE_OPACITY);
    anim.attr("TRANSLATE_X") = static_cast<uint32_t>(MV_ANIMATE_TRANSLATE_X);
    anim.attr("TRANSLATE_Y") = static_cast<uint32_t>(MV_ANIMATE_TRANSLATE_Y);
    anim.attr("VALUE") = static_cast<uint32_t>(MV_ANIMATE_VALUE);
    anim.attr("WIDTH") = static_cast<uint32_t>(MV_ANIMATE_WIDTH);
    anim.attr("HEIGHT") = static_cast<uint32_t>(MV_ANIMATE_HEIGHT);
    auto tr = mod.def_submodule("Transition", "Enter / exit transitions (enum mv_transition).");
    tr.attr("NONE") = static_cast<uint32_t>(MV_TRANSITION_NONE);
    tr.attr("FADE") = static_cast<uint32_t>(MV_TRANSITION_FADE);
    tr.attr("SLIDE_UP") = static_cast<uint32_t>(MV_TRANSITION_SLIDE_UP);
    tr.attr("SLIDE_DOWN") = static_cast<uint32_t>(MV_TRANSITION_SLIDE_DOWN);
    tr.attr("SLIDE_LEFT") = static_cast<uint32_t>(MV_TRANSITION_SLIDE_LEFT);
    tr.attr("SLIDE_RIGHT") = static_cast<uint32_t>(MV_TRANSITION_SLIDE_RIGHT);
    auto am = mod.def_submodule("Animations", "App animation modes (enum mv_animation_mode).");
    am.attr("SYSTEM") = static_cast<uint32_t>(MV_ANIMATIONS_SYSTEM);
    am.attr("ON") = static_cast<uint32_t>(MV_ANIMATIONS_ON);
    am.attr("OFF") = static_cast<uint32_t>(MV_ANIMATIONS_OFF);
    auto follow = mod.def_submodule("Follow", "Desktop settings the app follows (enum mv_follow_system_flags).");
    follow.attr("ACCENT") = static_cast<uint32_t>(MV_FOLLOW_ACCENT);
    follow.attr("COLOR_SCHEME") = static_cast<uint32_t>(MV_FOLLOW_COLOR_SCHEME);
    follow.attr("REDUCED_MOTION") = static_cast<uint32_t>(MV_FOLLOW_REDUCED_MOTION);
    auto combo = mod.def_submodule("Completion", "ComboBox completion (enum mv_combo_completion).");
    combo.attr("PREFIX") = static_cast<uint32_t>(MV_COMBO_PREFIX);
    combo.attr("CONTAINS") = static_cast<uint32_t>(MV_COMBO_CONTAINS);
    combo.attr("NONE") = static_cast<uint32_t>(MV_COMBO_NONE);
    auto change = mod.def_submodule("ModelChange", "Model change kinds (enum mv_model_change).");
    change.attr("ROWS_INSERTED") = static_cast<uint32_t>(MV_MODEL_ROWS_INSERTED);
    change.attr("ROWS_REMOVED") = static_cast<uint32_t>(MV_MODEL_ROWS_REMOVED);
    change.attr("CELLS_CHANGED") = static_cast<uint32_t>(MV_MODEL_CELLS_CHANGED);
    change.attr("RESET") = static_cast<uint32_t>(MV_MODEL_RESET);
    auto plural = mod.def_submodule("Plural", "CLDR plural categories (enum mv_plural_category).");
    plural.attr("ZERO") = static_cast<uint32_t>(MV_PLURAL_ZERO);
    plural.attr("ONE") = static_cast<uint32_t>(MV_PLURAL_ONE);
    plural.attr("TWO") = static_cast<uint32_t>(MV_PLURAL_TWO);
    plural.attr("FEW") = static_cast<uint32_t>(MV_PLURAL_FEW);
    plural.attr("MANY") = static_cast<uint32_t>(MV_PLURAL_MANY);
    plural.attr("OTHER") = static_cast<uint32_t>(MV_PLURAL_OTHER);
    auto ds = mod.def_submodule("DateStyle", "Date format lengths (enum mv_date_style).");
    ds.attr("SHORT") = static_cast<uint32_t>(MV_DATE_SHORT);
    ds.attr("MEDIUM") = static_cast<uint32_t>(MV_DATE_MEDIUM);
    ds.attr("LONG") = static_cast<uint32_t>(MV_DATE_LONG);
    ds.attr("FULL") = static_cast<uint32_t>(MV_DATE_FULL);
    auto nw = mod.def_submodule("NameWidth", "Month and weekday name widths (enum mv_name_width).");
    nw.attr("WIDE") = static_cast<uint32_t>(MV_NAME_WIDE);
    nw.attr("ABBREVIATED") = static_cast<uint32_t>(MV_NAME_ABBREVIATED);
    nw.attr("NARROW") = static_cast<uint32_t>(MV_NAME_NARROW);
    nw.attr("SHORT") = static_cast<uint32_t>(MV_NAME_SHORT);

    // ---- localization functions ----
    mod.def("easing", [](uint32_t e, double t, std::optional<std::tuple<float, float, float, float>> bezier) {
        float b[4] = {0.0f, 0.0f, 1.0f, 1.0f};
        if (bezier) {
            b[0] = std::get<0>(*bezier);
            b[1] = std::get<1>(*bezier);
            b[2] = std::get<2>(*bezier);
            b[3] = std::get<3>(*bezier);
        }
        return mv_easing_apply(bezier ? static_cast<uint32_t>(MV_EASE_CUBIC_BEZIER) : e, b, t);
    }, nb::arg("easing"), nb::arg("t"), nb::arg("bezier") = nb::none(), "Eased progress at t in 0..1.");
    mod.def("locale_resolve", [](const std::string &l) {
        return read_text([&](char *b, size_t n) { return mv_locale_resolve(l.c_str(), b, n); });
    }, "The built-in locale used for a BCP 47 or POSIX tag.");
    mod.def("locale_system", [] { return read_text([&](char *b, size_t n) { return mv_locale_system(b, n); }); });
    mod.def("locale_is_rtl", [](const std::string &l) { return mv_locale_is_rtl(l.c_str()); });
    mod.def("first_weekday", [](const std::string &l) { return mv_locale_first_weekday(l.c_str()); },
          "0 = Monday ... 6 = Sunday.");
    mod.def("month_name", [](const std::string &l, uint32_t month, uint32_t width) {
        return read_text([&](char *b, size_t n) { return mv_locale_month_name(l.c_str(), month, width, b, n); });
    }, nb::arg("locale"), nb::arg("month"), nb::arg("width") = static_cast<uint32_t>(MV_NAME_WIDE));
    mod.def("weekday_name", [](const std::string &l, uint32_t wd, uint32_t width) {
        return read_text([&](char *b, size_t n) { return mv_locale_weekday_name(l.c_str(), wd, width, b, n); });
    }, nb::arg("locale"), nb::arg("weekday"), nb::arg("width") = static_cast<uint32_t>(MV_NAME_WIDE),
       "weekday 0 = Monday.");
    mod.def("plural_category", [](const std::string &l, double n) { return mv_locale_plural_category(l.c_str(), n); });
    mod.def("format_number", [](const std::string &l, double v, int32_t decimals, bool grouping) {
        const uint32_t flags = grouping ? 0U : static_cast<uint32_t>(MV_NUMBER_NO_GROUPING);
        return read_text([&](char *b, size_t n) { return mv_format_number(l.c_str(), v, decimals, flags, b, n); });
    }, nb::arg("locale"), nb::arg("value"), nb::arg("decimals") = -1, nb::arg("grouping") = true);
    mod.def("format_percent", [](const std::string &l, double v, int32_t decimals) {
        return read_text([&](char *b, size_t n) { return mv_format_percent(l.c_str(), v, decimals, b, n); });
    }, nb::arg("locale"), nb::arg("fraction"), nb::arg("decimals") = 0);
    mod.def("format_currency", [](const std::string &l, double v, const std::string &code, int32_t decimals) {
        return read_text(
            [&](char *b, size_t n) { return mv_format_currency(l.c_str(), v, code.c_str(), decimals, b, n); });
    }, nb::arg("locale"), nb::arg("amount"), nb::arg("currency"), nb::arg("decimals") = -1);
    mod.def("parse_number", [](const std::string &l, const std::string &t) -> std::optional<double> {
        double v = 0.0;
        if (!mv_parse_number(l.c_str(), t.c_str(), &v)) {
            return std::nullopt;
        }
        return v;
    }, "A number written the locale's way, or None.");
    mod.def("format_date", [](const std::string &l, nb::handle date, uint32_t style) {
        int64_t days = 0;
        if (nb::isinstance<nb::int_>(date)) {
            days = nb::cast<int64_t>(date);
        } else {
            const auto t = nb::cast<std::tuple<int64_t, int64_t, int64_t>>(date);
            days = days_from_date(std::get<0>(t), std::get<1>(t), std::get<2>(t));
        }
        return read_text([&](char *b, size_t n) { return mv_format_date(l.c_str(), days, style, b, n); });
    }, nb::arg("locale"), nb::arg("date"), nb::arg("style") = static_cast<uint32_t>(MV_DATE_MEDIUM),
       "date: days since 1970-01-01, or (year, month, day).");
    mod.def("format_time", [](const std::string &l, uint32_t seconds, bool with_seconds) {
        return read_text([&](char *b, size_t n) { return mv_format_time(l.c_str(), seconds, with_seconds, b, n); });
    }, nb::arg("locale"), nb::arg("seconds_of_day"), nb::arg("with_seconds") = false);
    mod.def("days_from_date", &days_from_date, nb::arg("year"), nb::arg("month"), nb::arg("day"));
    mod.def("date_from_days", &date_from_days, nb::arg("days"));

    // ---- Value ----
    nb::class_<Value>(mod, "Signal", "A reactive number or text (mv_signal); bind it with Widget.bind.",
                      nb::type_slots(gc_slots<Value>()))
        .def("__init__", [](Value *self, nb::object app, nb::handle initial) { new (self) Value(app, initial); },
             nb::arg("app"), nb::arg("initial") = 0.0)
        .def_prop_rw("value", &Value::read, &Value::write)
        .def_prop_ro("is_text", &Value::is_text)
        .def("on_change", [](Value &v, nb::object fn) {
            Callback *cb = v.app()->keep(std::move(fn));
            uint32_t id = 0;
            check(mv_signal_subscribe(v.get(), value_trampoline, cb, &id), "mv_signal_subscribe");
            return id;
        }, "Call fn() after every change; returns a subscription id.")
        .def("unsubscribe", [](Value &v, uint32_t id) { check(mv_signal_unsubscribe(v.get(), id), "unsubscribe"); })
        .def("destroy", &Value::destroy);

    // ---- Model ----
    nb::class_<Model>(mod, "Model", "Rows of text cells shown by bound lists, tables, trees and dropdowns (mv_model).",
                      nb::type_slots(gc_slots<Model>()))
        .def("__init__", [](Model *self, nb::object app, const std::vector<std::string> &cols) {
            new (self) Model(app, cols);
        }, nb::arg("app"), nb::arg("columns"))
        .def("insert", &Model::insert, nb::arg("cells"), nb::arg("parent") = 0U, nb::arg("index") = -1,
             "Insert a row (under parent, 0 = top level); returns its id.")
        .def("append", [](Model &m, nb::args cells) {
            std::vector<std::string> v;
            for (nb::handle h : cells) {
                v.push_back(nb::cast<std::string>(nb::str(h)));
            }
            return m.insert(v, 0U, -1);
        }, "append(cell, cell, ...) -> row id at the top level.")
        .def("remove", [](Model &m, uint32_t id) { check(mv_model_remove_row(m.get(), id), "mv_model_remove_row"); })
        .def("clear", [](Model &m) { check(mv_model_clear(m.get()), "mv_model_clear"); })
        .def("set_cell", [](Model &m, uint32_t row, uint32_t column, const std::string &t) {
            check(mv_model_set_cell(m.get(), row, column, t.c_str()), "mv_model_set_cell");
            m.app()->raise_pending();
        })
        .def("cell", &Model::cell)
        .def("row", &Model::row)
        .def("children", &Model::children, nb::arg("parent") = 0U)
        .def("parent", [](Model &m, uint32_t id) { return mv_model_parent(m.get(), id); })
        .def("__contains__", [](Model &m, uint32_t id) { return mv_model_contains(m.get(), id); })
        .def("__len__", [](Model &m) { return mv_model_child_count(m.get(), 0); })
        .def_prop_ro("column_count", [](Model &m) { return mv_model_column_count(m.get()); })
        .def("set_column_title", [](Model &m, uint32_t c, const std::string &t) {
            check(mv_model_set_column_title(m.get(), c, t.c_str()), "set_column_title");
        })
        .def("set_display_column", [](Model &m, uint32_t c) {
            check(mv_model_set_display_column(m.get(), c), "set_display_column");
        })
        .def("sort", [](Model &m, int32_t column, bool descending) {
            check(mv_model_sort(m.get(), column, descending), "mv_model_sort");
        }, nb::arg("column"), nb::arg("descending") = false, "column -1 restores insertion order.")
        .def("set_filter", [](Model &m, std::optional<Value *> text, int32_t column) {
            check(mv_model_set_filter(m.get(), text && *text != nullptr ? (*text)->get() : nullptr, column),
                  "mv_model_set_filter");
        }, nb::arg("text").none(), nb::arg("column") = -1, "Show rows containing a text Value (None removes it).")
        .def_prop_ro("visible", &Model::visible, "Row ids that pass the filter, in view order (top level).")
        .def_prop_ro("visible_count", [](Model &m) { return mv_model_visible_count(m.get()); })
        .def("bind_count", [](Model &m, Widget &w, uint32_t property) {
            check(mv_widget_bind(w.get(), property, mv_model_count_signal(m.get())), "mv_widget_bind");
        }, nb::arg("widget"), nb::arg("property") = static_cast<uint32_t>(MV_WIDGET_PROP_TEXT),
           "Show the visible row count in a widget property.")
        .def("subscribe", [](Model &m, nb::object fn) {
            Callback *cb = m.app()->keep(std::move(fn));
            uint32_t id = 0;
            check(mv_model_subscribe(m.get(), model_trampoline, cb, &id), "mv_model_subscribe");
            return id;
        }, "fn(change, row_id) after every change (ModelChange.*).")
        .def("unsubscribe", [](Model &m, uint32_t id) { check(mv_model_unsubscribe(m.get(), id), "unsubscribe"); })
        .def("destroy", &Model::destroy);

    // ---- Style ----
    nb::class_<Style>(mod, "Style", "Named theme token overrides (mv_style).", nb::type_slots(gc_slots<Style>()))
        .def_prop_ro("name", &Style::name)
        .def("set_color", [](Style &s, const std::string &token, nb::handle color) {
            check(mv_style_set_color(s.get(), token.c_str(), to_color(color)), "mv_style_set_color");
            return &s;
        }, nb::rv_policy::reference)
        .def("set_number", [](Style &s, const std::string &token, float v) {
            check(mv_style_set_number(s.get(), token.c_str(), v), "mv_style_set_number");
            return &s;
        }, nb::rv_policy::reference)
        .def("set_font", [](Style &s, std::optional<std::string> family, float size, uint32_t weight) {
            check(mv_style_set_font(s.get(), opt_c(family), size, weight), "mv_style_set_font");
            return &s;
        }, nb::arg("family") = nb::none(), nb::arg("size") = 0.0f, nb::arg("weight") = 0U, nb::rv_policy::reference);

    // ---- PageCanvas ----
    nb::class_<PageCanvas>(mod, "PageCanvas", "A printed page, drawable during draw_page(page, info).")
        .def("fill_rect", &PageCanvas::fill_rect, nb::arg("x"), nb::arg("y"), nb::arg("width"), nb::arg("height"),
             nb::arg("color"))
        .def("fill_rounded_rect", &PageCanvas::fill_rounded_rect, nb::arg("x"), nb::arg("y"), nb::arg("width"),
             nb::arg("height"), nb::arg("radius"), nb::arg("color"))
        .def("draw_text", &PageCanvas::draw_text, nb::arg("text"), nb::arg("x"), nb::arg("y"), nb::arg("size") = 11.0f,
             nb::arg("color") = nb::make_tuple(0.0f, 0.0f, 0.0f), nb::arg("family") = "", nb::arg("weight") = 0U,
             nb::arg("max_width") = 0.0f, "Text with its top-left at (x, y) in points; returns (width, height).")
        .def("measure_text", &PageCanvas::measure_text, nb::arg("text"), nb::arg("size") = 11.0f,
             nb::arg("family") = "", nb::arg("weight") = 0U, nb::arg("max_width") = 0.0f);

    // ---- App ----
    app_cls
        .def("set_animations", [](App &a, uint32_t mode) { check(mv_app_set_animations(a.get(), mode), "set_animations"); })
        .def_prop_ro("animations_enabled", [](App &a) { return mv_app_animations_enabled(a.get()); })
        .def("advance_animations", [](App &a, uint32_t ms) {
            mv_app *p = a.get();
            mv_result r = MV_OK;
            {
                nb::gil_scoped_release release;
                r = mv_app_advance_animations(p, ms);
            }
            a.raise_pending();
            check(r, "advance_animations");
        }, "Tests and screenshots: run every animation forward by ms now.")
        .def("animate", [](App &a, double from, double to, uint32_t duration_ms, nb::object on_update,
                            nb::object on_finish, uint32_t easing, uint32_t delay_ms, uint32_t repeat, bool alternate) {
            Callback *cb = a.keep(std::move(on_update));
            cb->fn2 = std::move(on_finish);
            mv_animation_desc d{};
            d.struct_size = sizeof(d);
            d.property = MV_ANIMATE_CALLBACK;
            d.from = from;
            d.to = to;
            d.duration_ms = duration_ms;
            d.delay_ms = delay_ms;
            d.easing = easing;
            d.repeat = repeat;
            d.alternate = alternate;
            d.on_update = anim_update_trampoline;
            d.on_finish = anim_finish_trampoline;
            d.userdata = cb;
            uint32_t id = 0;
            check(mv_animation_start(a.get(), &d, &id), "mv_animation_start");
            return id;
        }, nb::arg("start"), nb::arg("end"), nb::arg("duration_ms"), nb::arg("on_update"), nb::arg("on_finish") = nb::none(),
           nb::arg("easing") = static_cast<uint32_t>(MV_EASE_STANDARD), nb::arg("delay_ms") = 0U,
           nb::arg("repeat") = 0U, nb::arg("alternate") = false,
           "on_update(value) every frame from start to end; returns the animation id.")
        .def("cancel_animation", [](App &a, uint32_t id, bool finish) {
            check(mv_animation_cancel(a.get(), id, finish), "mv_animation_cancel");
            a.raise_pending();
        }, nb::arg("animation_id"), nb::arg("finish") = false)
        .def("animation_running", [](App &a, uint32_t id) { return mv_animation_is_running(a.get(), id); })
        .def("stats", [](App &a) { return stats_dict(a.get()); }, "Windows, timers, animations, signals, models.")
        .def_prop_rw("follow_system", [](App &a) { return mv_app_get_follow_system(a.get()); },
                     [](App &a, uint32_t f) { check(mv_app_set_follow_system(a.get(), f), "set_follow_system"); })
        .def_prop_rw("accent_color", [](App &a) { return from_color(mv_app_get_accent_color(a.get())); },
                     [](App &a, nb::handle c) {
                         if (c.is_none()) {
                             check(mv_app_set_accent_color(a.get(), nullptr), "set_accent_color");
                         } else {
                             const mv_color col = to_color(c);
                             check(mv_app_set_accent_color(a.get(), &col), "set_accent_color");
                         }
                     }, nb::arg("color").none())
        .def("set_font_size", [](App &a, float s) { check(mv_app_set_font_size(a.get(), s), "set_font_size"); })
        .def("create_style", [](nb::object self, const std::string &name, std::optional<std::string> base) {
            App &a = nb::cast<App &>(self);
            mv_style *s = nullptr;
            check(mv_style_create(a.get(), name.c_str(), opt_c(base), &s), "mv_style_create");
            return Style(self, s, name);
        }, nb::arg("name"), nb::arg("base") = nb::none())
        .def("style", [](nb::object self, const std::string &name) -> std::optional<Style> {
            App &a = nb::cast<App &>(self);
            mv_style *s = mv_style_find(a.get(), name.c_str());
            if (s == nullptr) {
                return std::nullopt;
            }
            return Style(self, s, name);
        })
        .def_prop_rw("locale", [](App &a) { return std::string(mv_app_get_locale(a.get())); },
                     [](App &a, std::optional<std::string> l) {
                         check(mv_app_set_locale(a.get(), opt_c(l)), "set_locale");
                         a.raise_pending();
                     }, nb::arg("locale").none())
        .def_prop_ro("language", [](App &a) {
            return read_text([&](char *b, size_t n) { return mv_app_get_language(a.get(), b, n); });
        }, "The language the app's texts are shown in, as screen readers are told (\"\": unknown).")
        .def("set_source_language", [](App &a, std::optional<std::string> l) {
            check(mv_app_set_source_language(a.get(), opt_c(l)), "mv_app_set_source_language");
        }, nb::arg("language").none(),
           "The language of the texts in the app's code (the msgids), such as \"en\".")
        .def("load_po", [](App &a, const std::string &locale, const std::string &path) {
            uint32_t line = 0;
            const mv_result r = mv_app_load_po_file(a.get(), locale.c_str(), path.c_str(), &line);
            if (r == MV_ERROR_INVALID_ARGUMENT && line != 0) {
                throw nb::value_error((path + ":" + std::to_string(line) + ": not a valid .po entry").c_str());
            }
            check(r, "mv_app_load_po_file");
        })
        .def("load_po_data", [](App &a, const std::string &locale, const std::string &data) {
            uint32_t line = 0;
            const mv_result r = mv_app_load_po_data(a.get(), locale.c_str(), data.data(), data.size(), &line);
            if (r == MV_ERROR_INVALID_ARGUMENT && line != 0) {
                throw nb::value_error(("line " + std::to_string(line) + ": not a valid .po entry").c_str());
            }
            check(r, "mv_app_load_po_data");
        })
        .def("add_translation", [](App &a, const std::string &locale, const std::string &msgid,
                                    const std::string &msgstr, std::optional<std::string> context) {
            check(mv_app_add_translation(a.get(), locale.c_str(), opt_c(context), msgid.c_str(), msgstr.c_str()),
                  "mv_app_add_translation");
        }, nb::arg("locale"), nb::arg("msgid"), nb::arg("msgstr"), nb::arg("context") = nb::none())
        .def("add_plural_translation", [](App &a, const std::string &locale, const std::string &msgid,
                                           const std::string &msgid_plural, const std::vector<std::string> &forms,
                                           std::optional<std::string> context) {
            std::string packed;
            for (const std::string &f : forms) {
                packed += f;
                packed.push_back('\0');
            }
            packed.push_back('\0');
            check(mv_app_add_plural_translation(a.get(), locale.c_str(), opt_c(context), msgid.c_str(),
                                                msgid_plural.c_str(), packed.data()),
                  "mv_app_add_plural_translation");
        }, nb::arg("locale"), nb::arg("msgid"), nb::arg("msgid_plural"), nb::arg("forms"), nb::arg("context") = nb::none())
        .def("clear_translations", [](App &a) { mv_app_clear_translations(a.get()); })
        .def("tr", [](App &a, const std::string &msgid, std::optional<std::string> context) {
            return read_text([&](char *b, size_t n) { return mv_translate(a.get(), opt_c(context), msgid.c_str(), b, n); });
        }, nb::arg("msgid"), nb::arg("context") = nb::none(), "The translation in the app's locale, or msgid.")
        .def("tr_plural", [](App &a, const std::string &msgid, const std::string &msgid_plural, double n,
                              std::optional<std::string> context) {
            return read_text([&](char *b, size_t s) {
                return mv_translate_plural(a.get(), opt_c(context), msgid.c_str(), msgid_plural.c_str(), n, b, s);
            });
        }, nb::arg("msgid"), nb::arg("msgid_plural"), nb::arg("n"), nb::arg("context") = nb::none(),
           "The plural form for n, with {n} formatted for the locale.")
        .def("print", [](App &a, nb::object draw_page, uint32_t pages, const std::string &title,
                          std::optional<std::string> output_file, std::optional<std::string> printer,
                          nb::object on_done, float dpi, uint32_t copies, bool landscape, bool grayscale,
                          float margin_mm) {
            PrintArgs args;
            fill_print(args, a, std::move(draw_page), pages, title, std::move(output_file), std::move(printer),
                       std::move(on_done), dpi, copies, landscape, grayscale, margin_mm);
            mv_app *p = a.get();
            mv_result r = MV_OK;
            {
                nb::gil_scoped_release release; // renders every page
                r = mv_ui_print(p, &args.desc);
            }
            a.raise_pending();
            check(r, "mv_ui_print");
        }, nb::arg("draw_page"), nb::arg("pages"), nb::arg("title") = "", nb::arg("output_file") = nb::none(),
           nb::arg("printer") = nb::none(), nb::arg("on_done") = nb::none(), nb::arg("dpi") = 0.0f,
           nb::arg("copies") = 1U, nb::arg("landscape") = false, nb::arg("grayscale") = false,
           nb::arg("margin_mm") = 0.0f,
           "Print without a preview: draw_page(page, info) per page; on_done(status) when sent or written.")
        .def("print_preview", [](nb::object self, Window &owner, nb::object draw_page, uint32_t pages,
                                  const std::string &title, std::optional<std::string> output_file,
                                  std::optional<std::string> printer, nb::object on_done, float dpi, uint32_t copies,
                                  bool landscape, bool grayscale, float margin_mm) {
            App &a = nb::cast<App &>(self);
            PrintArgs args;
            fill_print(args, a, std::move(draw_page), pages, title, std::move(output_file), std::move(printer),
                       std::move(on_done), dpi, copies, landscape, grayscale, margin_mm);
            mv_ui_window *ow = owner.get();
            mv_ui_window *out = nullptr;
            mv_result r = MV_OK;
            {
                nb::gil_scoped_release release; // creates a window and renders the first page
                r = mv_ui_print_preview(ow, &args.desc, &out);
            }
            a.raise_pending();
            check(r, "mv_ui_print_preview");
            return Window(self, &a, out);
        }, nb::arg("owner"), nb::arg("draw_page"), nb::arg("pages"), nb::arg("title") = "",
           nb::arg("output_file") = nb::none(), nb::arg("printer") = nb::none(), nb::arg("on_done") = nb::none(),
           nb::arg("dpi") = 0.0f, nb::arg("copies") = 1U, nb::arg("landscape") = false, nb::arg("grayscale") = false,
           nb::arg("margin_mm") = 0.0f, "Open the print preview window; on_done(status) when it closes.")
        .def("inspector_open", [](nb::object self, Window &target) {
            App &a = nb::cast<App &>(self);
            mv_ui_window *t = target.get();
            mv_ui_window *out = nullptr;
            mv_result r = MV_OK;
            {
                nb::gil_scoped_release release;
                r = mv_ui_inspector_open(t, &out);
            }
            a.raise_pending();
            check(r, "mv_ui_inspector_open");
            return Window(self, &a, out);
        }, "Open the widget inspector for a window (tree, bounds, properties); returns its window.")
        .def("inspector_close", [](App &a) {
            const mv_result r = mv_ui_inspector_close(a.get());
            return r == MV_OK;
        })
        .def("inspector_select", [](App &a, std::optional<Widget *> w) {
            check(mv_ui_inspector_select(a.get(), w && *w != nullptr ? (*w)->get() : nullptr), "inspector_select");
        }, nb::arg("widget").none())
        .def_prop_ro("inspector_selected", [](nb::object self) -> std::optional<Widget> {
            App &a = nb::cast<App &>(self);
            mv_widget *w = mv_ui_inspector_selected(a.get());
            if (w == nullptr) {
                return std::nullopt;
            }
            return Widget(self, &a, w);
        })
        .def("set_inspector_shortcut", [](App &a, bool on) {
            check(mv_app_set_inspector_shortcut(a.get(), on), "set_inspector_shortcut");
        }, "Ctrl+Shift+I opens the inspector from any window.");

    // ---- Widget ----
    widget_cls
        .def("bind", [](Widget &w, uint32_t property, std::optional<Value *> v) {
            check(mv_widget_bind(w.get(), property, v && *v != nullptr ? (*v)->get() : nullptr), "mv_widget_bind");
            w.app()->raise_pending();
        }, nb::arg("property"), nb::arg("value").none(), "Follow a Value (two-way for inputs); None unbinds.")
        .def("on_select", [](Widget &w, nb::object fn) { connect(w, MV_WIDGET_EVENT_SELECT, std::move(fn)); return w; })
        .def("set_model", [](Widget &w, std::optional<Model *> model) {
            check(mv_widget_set_model(w.get(), model && *model != nullptr ? (*model)->get() : nullptr),
                  "mv_widget_set_model");
            w.app()->raise_pending();
        }, nb::arg("model").none())
        .def_prop_rw("model_row", [](Widget &w) { return mv_widget_get_model_row(w.get()); },
                     [](Widget &w, uint32_t id) {
                         check(mv_widget_select_model_row(w.get(), id), "mv_widget_select_model_row");
                         w.app()->raise_pending();
                     })
        .def("bind_model_row", [](Widget &w, std::optional<Value *> v) {
            check(mv_widget_bind_model_row(w.get(), v && *v != nullptr ? (*v)->get() : nullptr), "bind_model_row");
        }, nb::arg("value").none())
        // Accordion, Hyperlink, Toast, ComboBox
        .def("add_section", [](Widget &w, const std::string &title) {
            mv_widget *out = nullptr;
            check(mv_accordion_add_section(w.get(), title.c_str(), &out), "mv_accordion_add_section");
            return w.wrap(out);
        }, "Accordion: a new section (an EXPANDER) titled `title`.")
        .def("set_multiple", [](Widget &w, bool on) { check(mv_accordion_set_multiple(w.get(), on), "set_multiple"); })
        .def_prop_rw("url",
                     [](Widget &w) {
                         mv_widget *p = w.get();
                         return read_text([&](char *b, size_t n) { return mv_hyperlink_get_url(p, b, n); });
                     },
                     [](Widget &w, const std::string &u) { check(mv_hyperlink_set_url(w.get(), u.c_str()), "set_url"); })
        .def("show_toast", [](Widget &w, const std::string &text, uint32_t duration_ms, bool urgent) {
            check(mv_toast_show(w.get(), text.c_str(), duration_ms, urgent), "mv_toast_show");
        }, nb::arg("text"), nb::arg("duration_ms") = 4000U, nb::arg("urgent") = false)
        .def("set_action", [](Widget &w, std::optional<std::string> label) {
            check(mv_toast_set_action(w.get(), opt_c(label)), "mv_toast_set_action");
        }, nb::arg("label").none())
        .def("set_completion", [](Widget &w, uint32_t c) {
            check(mv_combo_box_set_completion(w.get(), c), "mv_combo_box_set_completion");
        })
        .def_prop_ro("suggestion_count", [](Widget &w) { return mv_combo_box_suggestion_count(w.get()); })
        // Animations and transitions
        .def("animate", [](Widget &w, uint32_t property, double to, uint32_t duration_ms, uint32_t easing) {
            uint32_t id = 0;
            check(mv_widget_animate(w.get(), property, to, duration_ms, easing, &id), "mv_widget_animate");
            return id;
        }, nb::arg("property"), nb::arg("to"), nb::arg("duration_ms") = 200U,
           nb::arg("easing") = static_cast<uint32_t>(MV_EASE_STANDARD))
        .def_prop_rw("opacity", [](Widget &w) { return mv_widget_get_opacity(w.get()); },
                     [](Widget &w, float o) { check(mv_widget_set_opacity(w.get(), o), "set_opacity"); })
        .def_prop_rw("translation",
                     [](Widget &w) {
                         float x = 0.0f;
                         float y = 0.0f;
                         check(mv_widget_get_translation(w.get(), &x, &y), "get_translation");
                         return std::make_pair(x, y);
                     },
                     [](Widget &w, std::pair<float, float> t) {
                         check(mv_widget_set_translation(w.get(), t.first, t.second), "set_translation");
                     })
        .def("set_transition", [](Widget &w, uint32_t t, uint32_t duration_ms, uint32_t easing) {
            check(mv_widget_set_transition(w.get(), t, duration_ms, easing), "mv_widget_set_transition");
        }, nb::arg("transition"), nb::arg("duration_ms") = 200U, nb::arg("easing") = static_cast<uint32_t>(MV_EASE_STANDARD))
        .def("destroy_animated", [](Widget &w) {
            mv_widget *p = w.get();
            w.app()->forget_tree(p); // gone for Python now; the C widget goes after its exit transition
            check(mv_widget_destroy_animated(p), "mv_widget_destroy_animated");
        })
        // Theming
        .def_prop_rw("style",
                     [](Widget &w) {
                         mv_widget *p = w.get();
                         return read_text([&](char *b, size_t n) { return mv_widget_get_style_name(p, b, n); });
                     },
                     [](Widget &w, nb::handle s) {
                         std::string name;
                         if (nb::isinstance<Style>(s)) {
                             name = nb::cast<Style &>(s).name();
                         } else if (!s.is_none()) {
                             name = nb::cast<std::string>(s);
                         }
                         check(mv_widget_set_style_name(w.get(), name.c_str()), "mv_widget_set_style_name");
                     }, nb::arg("style").none())
        .def("theme_color", [](Widget &w, const std::string &token) {
            mv_color c{};
            check(mv_widget_get_theme_color(w.get(), token.c_str(), &c), "mv_widget_get_theme_color");
            return from_color(c);
        })
        .def("theme_number", [](Widget &w, const std::string &token) {
            float v = 0.0f;
            check(mv_widget_get_theme_number(w.get(), token.c_str(), &v), "mv_widget_get_theme_number");
            return v;
        })
        // Localization
        .def("set_text_key", [](Widget &w, const std::string &msgid, std::optional<std::string> context) {
            check(mv_widget_set_text_key(w.get(), opt_c(context), msgid.c_str()), "mv_widget_set_text_key");
        }, nb::arg("msgid"), nb::arg("context") = nb::none(), "Show the translation of msgid; follows App.locale.")
        // Calendar / date picker as days since 1970-01-01
        .def_prop_rw("days", [](Widget &w) { return static_cast<int64_t>(mv_widget_get_value(w.get())); },
                     [](Widget &w, int64_t d) {
                         check(mv_widget_set_value(w.get(), static_cast<double>(d)), "set_value");
                         w.app()->raise_pending();
                     });
}
