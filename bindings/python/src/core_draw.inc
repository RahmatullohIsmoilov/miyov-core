// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Drawing and layout for `import miyov.core` (Library mode): Canvas, Font,
// TextLayout, Image and LayoutNode. Included by core_module.cpp inside its
// anonymous namespace.
//
// A frame is recorded while Python runs and drawn in one go when it ends:
// text shaping, painting and the GPU submission of the whole frame run with
// the GIL released once. Releasing it around every small call instead would
// let a busy Python thread take it many times per frame, and each time cost
// up to sys.getswitchinterval() to get it back.

mv_color color_of(nb::handle h) {
    if (nb::isinstance<nb::str>(h)) {
        const std::string s = nb::cast<std::string>(h);
        const size_t start = !s.empty() && s[0] == '#' ? 1 : 0;
        const size_t n = s.size() - start;
        if ((n != 6 && n != 8) || s.find_first_not_of("0123456789abcdefABCDEF", start) != std::string::npos) {
            throw nb::value_error("color: expected '#rrggbb' or '#rrggbbaa'");
        }
        const unsigned long v = std::stoul(s.substr(start), nullptr, 16);
        const unsigned long rgba = n == 6 ? (v << 8U) | 0xFFUL : v;
        const auto part = [&](unsigned shift) { return static_cast<float>((rgba >> shift) & 0xFFUL) / 255.0f; };
        return mv_color{part(24), part(16), part(8), part(0)};
    }
    const std::vector<float> c = nb::cast<std::vector<float>>(h);
    if (c.size() != 3 && c.size() != 4) {
        throw nb::value_error("color: expected (r, g, b) or (r, g, b, a) in 0..1, or '#rrggbb'");
    }
    return mv_color{c[0], c[1], c[2], c.size() == 4 ? c[3] : 1.0f};
}

// Fonts, glyphs and shaping caches shared by every Library mode canvas.
// Never destroyed: Font objects may live until the interpreter exits.
mv_text_context *text_context() {
    static mv_text_context *context = [] {
        mv_text_context *c = nullptr;
        check_result(mv_text_context_create(&c), "mv_text_context_create");
        return c;
    }();
    return context;
}

// Python frees an object on the thread that drops its last reference, and its
// garbage collector runs on any thread. The text context belongs to the UI
// thread, so a font or layout freed elsewhere is handed to the loop.
class ThreadBound {
  protected:
    template <void (*Destroy)(void *)> void free_native(void *native) const {
        if (native == nullptr || std::this_thread::get_id() == thread_) {
            Destroy(native);
        } else {
            mv_loop_post(Destroy, native); // no memory: leaked, never raced
        }
    }

  private:
    std::thread::id thread_ = std::this_thread::get_id();
};

// ---- Font ----------------------------------------------------------------------------------

class Font : ThreadBound {
  public:
    Font(const std::string &family, float size, uint32_t weight, bool italic) : size_(size) {
        mv_font_desc d{};
        d.struct_size = sizeof(d);
        d.family = family.empty() ? nullptr : family.c_str();
        d.size = size;
        d.weight = weight;
        d.italic = italic;
        check_result(mv_font_create(text_context(), &d, &font_), "mv_font_create");
    }
    ~Font() { free_native<destroy>(font_); }
    static void destroy(void *font) { mv_font_destroy(static_cast<mv_font *>(font)); }
    Font(const Font &) = delete;
    Font &operator=(const Font &) = delete;

    mv_font *get() const { return font_; }
    float size() const { return size_; }
    std::tuple<float, float, float, float> metrics() const {
        mv_font_metrics m{};
        check_result(mv_font_get_metrics(font_, &m), "mv_font_get_metrics");
        return {m.ascent, m.descent, m.line_gap, m.line_height};
    }
    std::vector<std::string> families() const {
        std::vector<std::string> out;
        for (size_t i = 0;; ++i) {
            const size_t n = mv_font_get_face_family(font_, i, nullptr, 0);
            if (n == 0) {
                return out;
            }
            std::string s(n + 1, '\0');
            mv_font_get_face_family(font_, i, s.data(), s.size());
            s.resize(n);
            out.push_back(std::move(s));
        }
    }

  private:
    mv_font *font_ = nullptr;
    float size_;
};

// ---- TextLayout ------------------------------------------------------------------------------

mv_text_layout_desc layout_desc(const std::string &text, mv_font *font, float max_width, uint32_t align,
                                float line_spacing) {
    mv_text_layout_desc d{};
    d.struct_size = sizeof(d);
    d.utf8 = text.c_str();
    d.utf8_length = text.size();
    d.font = font;
    d.max_width = max_width;
    d.align = align;
    d.line_spacing = line_spacing;
    return d;
}

class TextLayout : ThreadBound {
  public:
    TextLayout(const std::string &text, nb::object font, float max_width, uint32_t align, float line_spacing)
        : font_(std::move(font)) {
        const mv_text_layout_desc d =
            layout_desc(text, nb::cast<Font &>(font_).get(), max_width, align, line_spacing);
        mv_text_context *context = text_context();
        mv_result r = MV_OK;
        {
            nb::gil_scoped_release release; // shaping and line breaking
            r = mv_text_layout_create(context, &d, &layout_);
        }
        check_result(r, "mv_text_layout_create");
    }
    ~TextLayout() { free_native<destroy>(layout_); }
    static void destroy(void *layout) { mv_text_layout_destroy(static_cast<mv_text_layout *>(layout)); }
    TextLayout(const TextLayout &) = delete;
    TextLayout &operator=(const TextLayout &) = delete;

    mv_text_layout *get() const { return layout_; }
    mv_text_metrics metrics() const {
        mv_text_metrics m{};
        check_result(mv_text_layout_get_metrics(layout_, &m), "mv_text_layout_get_metrics");
        return m;
    }
    size_t hit_test(float x, float y) const {
        size_t offset = 0;
        check_result(mv_text_layout_hit_test(layout_, mv_point{x, y}, &offset), "mv_text_layout_hit_test");
        return offset;
    }
    std::tuple<float, float, float, float> caret(size_t offset) const {
        mv_rect r{};
        check_result(mv_text_layout_caret_rect(layout_, offset, &r), "mv_text_layout_caret_rect");
        return {r.x, r.y, r.width, r.height};
    }
    std::vector<std::tuple<float, float, float, float>> selection(size_t start, size_t end) const {
        size_t count = 0;
        mv_result r = mv_text_layout_selection_rects(layout_, start, end, nullptr, 0, &count);
        std::vector<mv_rect> rects(count);
        if (count > 0) {
            r = mv_text_layout_selection_rects(layout_, start, end, rects.data(), rects.size(), &count);
        }
        check_result(r, "mv_text_layout_selection_rects");
        std::vector<std::tuple<float, float, float, float>> out;
        for (const mv_rect &q : rects) {
            out.emplace_back(q.x, q.y, q.width, q.height);
        }
        return out;
    }
    size_t move_caret(size_t offset, uint32_t motion) const {
        size_t out = offset;
        check_result(mv_text_layout_move_caret(layout_, offset, motion, &out), "mv_text_layout_move_caret");
        return out;
    }

  private:
    nb::object font_; // must outlive the layout
    mv_text_layout *layout_ = nullptr;
};

// ---- Image -------------------------------------------------------------------------------------

class Image {
  public:
    Image(const nb::bytes &rgba, int32_t width, int32_t height) : width_(width), height_(height) {
        static std::atomic<uint64_t> next_id{1};
        // Far from the ids the glyph atlas and the framework's icons use.
        view_.id = (uint64_t{0x4D56} << 48U) | next_id.fetch_add(1);
        view_.struct_size = sizeof(view_);
        view_.format = MV_PIXEL_RGBA8_PREMUL;
        update(rgba);
    }
    void update(const nb::bytes &rgba) {
        if (width_ <= 0 || height_ <= 0 ||
            rgba.size() != static_cast<size_t>(width_) * static_cast<size_t>(height_) * 4U) {
            throw nb::value_error("Image: need width * height * 4 bytes of RGBA8");
        }
        const auto *in = reinterpret_cast<const uint8_t *>(rgba.c_str());
        pixels_.resize(rgba.size());
        for (size_t i = 0; i < pixels_.size(); i += 4) {
            const uint32_t a = in[i + 3];
            for (size_t c = 0; c < 3; ++c) {
                pixels_[i + c] = static_cast<uint8_t>((in[i + c] * a + 127U) / 255U);
            }
            pixels_[i + 3] = static_cast<uint8_t>(a);
        }
        view_.width = width_;
        view_.height = height_;
        view_.stride = width_ * 4;
        view_.pixels = pixels_.data();
        view_.dirty_base_version = view_.version;
        ++view_.version;
        view_.dirty = mv_irect{0, 0, width_, height_};
    }
    const mv_image_view &view() const { return view_; }
    int32_t width() const { return width_; }
    int32_t height() const { return height_; }

  private:
    int32_t width_;
    int32_t height_;
    std::vector<uint8_t> pixels_; // premultiplied
    mv_image_view view_{};
};

// ---- Canvas ---------------------------------------------------------------------------------------

class Canvas : public WindowPart {
  public:
    Canvas(nb::object window, uint32_t backend) : window_obj_(std::move(window)) {
        window_ = nb::cast<CoreWindow *>(window_obj_);
        mv_surface_desc surface = window_surface();
        mv_canvas_desc d{};
        d.struct_size = sizeof(d);
        d.backend = backend;
        d.surface = &surface;
        mv_result r = MV_OK;
        {
            nb::gil_scoped_release release; // creates the GPU device
            r = mv_canvas_create(&d, &canvas_);
        }
        check_result(r, "mv_canvas_create");
        surface_ = surface;
        window_->attach(this);
    }
    ~Canvas() override { destroy(); }
    Canvas(const Canvas &) = delete;
    Canvas &operator=(const Canvas &) = delete;

    void window_gone() override { release(); }
    void destroy() {
        if (window_ != nullptr) {
            window_->detach(this);
        }
        release();
    }
    double last_present() const { return presented_; }
    double render_time() const { return render_time_; }
    int traverse(visitproc visit, void *arg) const {
        Py_VISIT(window_obj_.ptr());
        for (const nb::object &o : used_) {
            Py_VISIT(o.ptr());
        }
        return 0;
    }
    void clear_refs() {
        destroy();
        window_obj_.reset();
        used_.clear();
    }
    bool alive() const { return canvas_ != nullptr; }

    mv_canvas *get() const {
        if (canvas_ == nullptr) {
            throw std::runtime_error("this canvas was destroyed");
        }
        return canvas_;
    }

    // ---- a frame ----
    void set_damage(std::optional<std::tuple<int32_t, int32_t, int32_t, int32_t>> damage) {
        get();
        if (damage) {
            damage_ = mv_irect{std::get<0>(*damage), std::get<1>(*damage), std::get<2>(*damage), std::get<3>(*damage)};
        } else {
            damage_.reset();
        }
    }
    void begin() {
        get();
        if (recording_) {
            throw std::runtime_error("a frame is already open on this canvas");
        }
        recording_ = true;
        clips_ = 0;
    }
    void discard() {
        ops_.clear();
        used_.clear();
        damage_.reset();
        recording_ = false;
    }
    void end() {
        if (!recording_) {
            throw std::runtime_error("no frame is open on this canvas");
        }
        mv_surface_desc surface{};
        try {
            get();
            surface = window_surface();
        } catch (...) {
            discard();
            throw;
        }
        const bool resized = surface.pixel_width != surface_.pixel_width ||
                             surface.pixel_height != surface_.pixel_height || surface.dpi_scale != surface_.dpi_scale;
        const char *what = "";
        mv_result r = MV_OK;
        {
            nb::gil_scoped_release release; // text layout, painting, GPU submission
            r = draw(surface, resized, what);
        }
        if (r == MV_OK) {
            surface_ = surface;
        }
        discard();
        check_result(r, what);
    }

    // ---- recording (GIL held, no drawing yet) ----
    void clear(nb::handle color) {
        Op &op = add(Op::CLEAR);
        op.color = color_of(color);
    }
    void fill_rect(float x, float y, float w, float h, nb::handle color, float radius) {
        const mv_color c = color_of(color);
        Op &op = add(radius > 0.0f ? Op::ROUNDED_RECT : Op::RECT);
        op.rect = mv_rect{x, y, w, h};
        op.color = c;
        op.a = radius;
    }
    void fill_gradient(float x, float y, float w, float h, std::pair<float, float> start, std::pair<float, float> end,
                       const std::vector<std::pair<float, nb::object>> &stops) {
        if (stops.size() < 2 || stops.size() > 64) {
            throw nb::value_error("fill_gradient: give 2 to 64 stops");
        }
        std::vector<mv_gradient_stop> s;
        for (const auto &st : stops) {
            s.push_back(mv_gradient_stop{st.first, color_of(st.second)});
        }
        Op &op = add(Op::GRADIENT);
        op.rect = mv_rect{x, y, w, h};
        op.p = mv_point{start.first, start.second};
        op.q = mv_point{end.first, end.second};
        op.stops = std::move(s);
    }
    void draw_shadow(float x, float y, float w, float h, float blur, nb::handle color, std::pair<float, float> offset,
                     float radius) {
        const mv_color c = color_of(color);
        Op &op = add(Op::SHADOW);
        op.rect = mv_rect{x, y, w, h};
        op.a = radius;
        op.b = blur;
        op.p = mv_point{offset.first, offset.second};
        op.color = c;
    }
    void push_clip(float x, float y, float w, float h) {
        if (clips_ >= MV_CANVAS_MAX_CLIP_DEPTH) {
            throw std::runtime_error("push_clip: too many nested clips");
        }
        Op &op = add(Op::PUSH_CLIP);
        op.rect = mv_rect{x, y, w, h};
        ++clips_;
    }
    void pop_clip() {
        if (clips_ == 0) {
            throw std::runtime_error("pop_clip without push_clip");
        }
        add(Op::POP_CLIP);
        --clips_;
    }
    void draw_text(const std::string &text, float x, float y, nb::object font, nb::handle color, float max_width,
                   uint32_t align) {
        const mv_color c = color_of(color);
        mv_font *f = nb::cast<Font &>(font).get();
        Op &op = add(Op::TEXT);
        op.text = text;
        op.font = f;
        op.p = mv_point{x, y};
        op.a = max_width;
        op.align = align;
        op.color = c;
        used_.push_back(std::move(font));
    }
    void draw_layout(nb::object layout, float x, float y, nb::handle color) {
        const mv_color c = color_of(color);
        mv_text_layout *l = nb::cast<TextLayout &>(layout).get();
        Op &op = add(Op::LAYOUT);
        op.layout = l;
        op.p = mv_point{x, y};
        op.color = c;
        used_.push_back(std::move(layout));
    }
    void draw_image(nb::object image, float x, float y, float opacity) {
        const Image *i = &nb::cast<Image &>(image);
        Op &op = add(Op::IMAGE);
        op.image = i;
        op.p = mv_point{x, y};
        op.color = mv_color{1.0f, 1.0f, 1.0f, opacity};
        used_.push_back(std::move(image));
    }

    // ---- other calls ----
    void trim() {
        mv_canvas *c = get();
        mv_result r = MV_OK;
        {
            nb::gil_scoped_release release;
            r = mv_canvas_trim(c);
            mv_text_context_trim(text_context());
        }
        check_result(r, "mv_canvas_trim");
    }
    uint32_t backend() const { return mv_canvas_backend(get()); }
    std::string description() const { return mv_canvas_backend_description(get()); }
    bool transparent() const { return mv_canvas_supports_transparency(get()); }
    std::tuple<nb::bytes, int32_t, int32_t> read_pixels() const {
        const uint8_t *px = nullptr;
        int32_t w = 0;
        int32_t h = 0;
        check_result(mv_canvas_read_pixels(get(), &px, &w, &h), "mv_canvas_read_pixels");
        return {nb::bytes(px, static_cast<size_t>(w) * static_cast<size_t>(h) * 4U), w, h};
    }

  private:
    struct Op {
        enum Kind : uint8_t {
            CLEAR,
            RECT,
            ROUNDED_RECT,
            GRADIENT,
            SHADOW,
            PUSH_CLIP,
            POP_CLIP,
            TEXT,
            LAYOUT,
            IMAGE
        };
        Kind kind = CLEAR;
        uint32_t align = 0;
        mv_rect rect{};
        mv_color color{};
        mv_point p{};
        mv_point q{};
        float a = 0.0f;
        float b = 0.0f;
        std::vector<mv_gradient_stop> stops;
        std::string text;
        mv_font *font = nullptr;
        mv_text_layout *layout = nullptr;
        const Image *image = nullptr;
    };
    struct GlyphSink {
        mv_canvas *canvas;
        mv_color color;
        mv_result result;
    };

    static void glyph_batch(const mv_image_view *atlas, const mv_image_quad *quads, size_t count, void *userdata) {
        auto *s = static_cast<GlyphSink *>(userdata);
        const mv_result r = mv_canvas_draw_image_quads(s->canvas, atlas, quads, count, s->color);
        if (r != MV_OK) {
            s->result = r;
        }
    }
    static mv_corner_radii corners(float r) {
        mv_corner_radii c{};
        c.top_left = r;
        c.top_right = r;
        c.bottom_right = r;
        c.bottom_left = r;
        return c;
    }

    Op &add(Op::Kind kind) {
        if (!recording_) {
            throw std::runtime_error("draw inside `with canvas:` (no frame is open)");
        }
        ops_.emplace_back();
        ops_.back().kind = kind;
        return ops_.back();
    }

    // Runs without the GIL: only C calls and data recorded above.
    mv_result draw(const mv_surface_desc &surface, bool resized, const char *&what) {
        const double started = clock_seconds();
        if (resized) {
            what = "mv_canvas_resize";
            if (const mv_result r = mv_canvas_resize(canvas_, &surface); r != MV_OK) {
                return r;
            }
            damage_.reset(); // the contents are gone: repaint everything
        }
        what = "mv_canvas_begin_frame";
        if (const mv_result r = mv_canvas_begin_frame(canvas_, damage_ ? &*damage_ : nullptr); r != MV_OK) {
            return r;
        }
        mv_result first = MV_OK;
        const char *failed = "";
        for (const Op &op : ops_) {
            const char *name = "";
            const mv_result r = draw_op(op, surface.dpi_scale, name);
            if (r != MV_OK && first == MV_OK) {
                first = r;
                failed = name;
            }
        }
        const double ready = clock_seconds();
        wait_for_present_time();
        const double due = clock_seconds();
        what = "mv_canvas_end_frame"; // also after a failed call, to close the frame
        const mv_result r = mv_canvas_end_frame(canvas_);
        presented_ = clock_seconds();
        render_time_ = (ready - started) + (presented_ - due);
        if (first != MV_OK) {
            what = failed;
            return first;
        }
        return r;
    }
    mv_result draw_op(const Op &op, float scale, const char *&name) {
        switch (op.kind) {
        case Op::CLEAR:
            name = "mv_canvas_clear";
            return mv_canvas_clear(canvas_, op.color);
        case Op::RECT:
            name = "mv_canvas_fill_rect";
            return mv_canvas_fill_rect(canvas_, &op.rect, op.color);
        case Op::ROUNDED_RECT: {
            name = "mv_canvas_fill_rounded_rect";
            const mv_corner_radii c = corners(op.a);
            return mv_canvas_fill_rounded_rect(canvas_, &op.rect, &c, op.color);
        }
        case Op::GRADIENT:
            name = "mv_canvas_fill_linear_gradient";
            return mv_canvas_fill_linear_gradient(canvas_, &op.rect, op.p, op.q, op.stops.data(), op.stops.size());
        case Op::SHADOW: {
            name = "mv_canvas_draw_rounded_shadow";
            const mv_corner_radii c = corners(op.a);
            return mv_canvas_draw_rounded_shadow(canvas_, &op.rect, &c, op.b, op.p, op.color);
        }
        case Op::PUSH_CLIP:
            name = "mv_canvas_push_clip";
            return mv_canvas_push_clip(canvas_, &op.rect);
        case Op::POP_CLIP:
            name = "mv_canvas_pop_clip";
            return mv_canvas_pop_clip(canvas_);
        case Op::TEXT: {
            name = "mv_text_layout_create";
            const mv_text_layout_desc d = layout_desc(op.text, op.font, op.a, op.align, 0.0f);
            mv_text_layout *layout = nullptr;
            if (const mv_result r = mv_text_layout_create(text_context(), &d, &layout); r != MV_OK) {
                return r;
            }
            const mv_result r = draw_glyphs(layout, op, scale);
            mv_text_layout_destroy(layout);
            name = "mv_text_layout_draw";
            return r;
        }
        case Op::LAYOUT:
            name = "mv_text_layout_draw";
            return draw_glyphs(op.layout, op, scale);
        case Op::IMAGE: {
            name = "mv_canvas_draw_image_quads";
            const mv_image_view &v = op.image->view();
            const mv_image_quad quad{static_cast<int32_t>(std::lround(op.p.x * scale)),
                                     static_cast<int32_t>(std::lround(op.p.y * scale)),
                                     0,
                                     0,
                                     v.width,
                                     v.height};
            return mv_canvas_draw_image_quads(canvas_, &v, &quad, 1, op.color);
        }
        }
        return MV_OK;
    }
    mv_result draw_glyphs(mv_text_layout *layout, const Op &op, float scale) {
        GlyphSink sink{canvas_, op.color, MV_OK};
        const mv_result r = mv_text_layout_draw(layout, op.p, scale, nullptr, glyph_batch, &sink);
        return r != MV_OK ? r : sink.result;
    }

    mv_surface_desc window_surface() const {
        mv_surface_desc s{};
        s.struct_size = sizeof(s);
        check_result(mv_window_get_surface(window_->get(), &s), "mv_window_get_surface");
        return s;
    }
    void release() {
        if (canvas_ != nullptr) {
            mv_canvas_destroy(canvas_);
            canvas_ = nullptr;
        }
        window_ = nullptr;
    }

    nb::object window_obj_;
    CoreWindow *window_ = nullptr;
    mv_canvas *canvas_ = nullptr;
    mv_surface_desc surface_{};
    std::optional<mv_irect> damage_;
    double presented_ = 0.0;
    double render_time_ = 0.0;
    std::vector<Op> ops_;
    std::vector<nb::object> used_; // fonts, layouts and images of this frame
    uint32_t clips_ = 0;
    bool recording_ = false;
};

// ---- LayoutNode --------------------------------------------------------------------------------------

// A flexbox / grid node. The parent's Python object keeps its children's.
class LayoutNode {
  public:
    explicit LayoutNode(const nb::dict &style) {
        check_result(mv_layout_node_create(&node_), "mv_layout_node_create");
        try {
            set_style(style);
        } catch (...) {
            mv_layout_node_destroy(node_);
            throw;
        }
    }
    ~LayoutNode() {
        release_children(); // they may outlive this node
        mv_layout_node_destroy(node_);
    }
    LayoutNode(const LayoutNode &) = delete;
    LayoutNode &operator=(const LayoutNode &) = delete;

    int traverse(visitproc visit, void *arg) const {
        Py_VISIT(measure_.ptr());
        for (const nb::object &c : children_) {
            Py_VISIT(c.ptr());
        }
        return 0;
    }
    void clear() {
        mv_layout_node_set_measure(node_, nullptr, nullptr);
        measure_.reset();
        release_children();
    }

    void set_style(const nb::dict &fields) {
        mv_layout_style s{};
        check_result(mv_layout_style_init(&s, sizeof(s)), "mv_layout_style_init");
        miyov_py::update_layout_style(s, fields);
        check_result(mv_layout_node_set_style(node_, &s), "mv_layout_node_set_style");
    }
    void set_tracks(uint32_t axis, const std::vector<nb::object> &tracks) {
        std::vector<mv_grid_track> t;
        for (const nb::object &o : tracks) {
            t.push_back(miyov_py::to_track(o));
        }
        check_result(mv_layout_node_set_grid_template(node_, axis, t.empty() ? nullptr : t.data(), t.size()),
                     "mv_layout_node_set_grid_template");
    }
    void set_measure(nb::object fn) {
        if (!fn.is_none() && !PyCallable_Check(fn.ptr())) {
            throw nb::type_error("measure must be callable or None");
        }
        const bool on = !fn.is_none();
        measure_ = std::move(fn);
        check_result(mv_layout_node_set_measure(node_, on ? measure_trampoline : nullptr, this),
                     "mv_layout_node_set_measure");
    }
    void insert(nb::object child_obj, int64_t index) {
        LayoutNode &child = nb::cast<LayoutNode &>(child_obj);
        for (const LayoutNode *n = this; n != nullptr; n = n->parent_) {
            if (n == &child) {
                throw nb::value_error("a node cannot contain itself");
            }
        }
        if (child.parent_ != nullptr) {
            child.parent_->remove(child);
        }
        const size_t at = index < 0 ? children_.size() : std::min(static_cast<size_t>(index), children_.size());
        check_result(mv_layout_node_insert_child(node_, child.node_, at), "mv_layout_node_insert_child");
        child.parent_ = this;
        children_.insert(children_.begin() + static_cast<std::ptrdiff_t>(at), std::move(child_obj));
    }
    void remove(LayoutNode &child) {
        for (auto it = children_.begin(); it != children_.end(); ++it) {
            if (&nb::cast<LayoutNode &>(*it) == &child) {
                check_result(mv_layout_node_remove_child(node_, child.node_), "mv_layout_node_remove_child");
                child.parent_ = nullptr;
                const nb::object keep = std::move(*it);
                children_.erase(it);
                return;
            }
        }
        throw nb::value_error("remove: not a child of this node");
    }
    std::vector<nb::object> children() const { return children_; }
    LayoutNode *parent() const { return parent_; }
    void mark_dirty() { mv_layout_node_mark_dirty(node_); }
    void compute(std::optional<float> width, std::optional<float> height) {
        const float unbounded = std::numeric_limits<float>::infinity();
        const mv_size available{width.value_or(unbounded), height.value_or(unbounded)};
        mv_result r = MV_OK;
        {
            nb::gil_scoped_release release; // measure callbacks take it back
            r = mv_layout_compute(node_, available);
        }
        raise_pending();
        check_result(r, "mv_layout_compute");
    }
    std::tuple<float, float, float, float> frame() const {
        mv_rect f{};
        check_result(mv_layout_node_get_frame(node_, &f), "mv_layout_node_get_frame");
        return {f.x, f.y, f.width, f.height};
    }

  private:
    static mv_size measure_trampoline(mv_layout_node *, mv_size available, void *userdata) {
        auto *self = static_cast<LayoutNode *>(userdata);
        mv_size out{0.0f, 0.0f};
        guarded([&] {
            const auto s = nb::cast<std::pair<float, float>>(self->measure_(available.width, available.height));
            out = mv_size{s.first, s.second};
        });
        return out;
    }
    void release_children() {
        std::vector<nb::object> gone = std::move(children_);
        children_.clear();
        for (const nb::object &c : gone) {
            LayoutNode &child = nb::cast<LayoutNode &>(c);
            mv_layout_node_remove_child(node_, child.node_);
            child.parent_ = nullptr;
        }
    }

    mv_layout_node *node_ = nullptr;
    LayoutNode *parent_ = nullptr;
    std::vector<nb::object> children_;
    nb::object measure_;
};

// Canvas::clear() draws, so the collector's hook has another name.
struct CanvasSlots {
    static int traverse(PyObject *self, visitproc visit, void *arg) {
        Py_VISIT(Py_TYPE(self));
        return nb::inst_ready(self) ? nb::inst_ptr<Canvas>(self)->traverse(visit, arg) : 0;
    }
    static int clear(PyObject *self) {
        if (nb::inst_ready(self)) {
            nb::inst_ptr<Canvas>(self)->clear_refs();
        }
        return 0;
    }
};
PyType_Slot canvas_slots[] = {{Py_tp_traverse, reinterpret_cast<void *>(&CanvasSlots::traverse)},
                              {Py_tp_clear, reinterpret_cast<void *>(&CanvasSlots::clear)},
                              {0, nullptr}};

void register_core_draw(nb::module_ &m) {
    m.def("register_font", [](const std::string &family, const std::string &path) {
        check_result(mv_font_register_file(text_context(), family.c_str(), path.c_str()), "mv_font_register_file");
    }, nb::arg("family"), nb::arg("path"), "Make a font file usable as `family` in Font.");
    m.def("register_font_data", [](const std::string &family, const nb::bytes &data) {
        check_result(mv_font_register_memory(text_context(), family.c_str(), data.c_str(), data.size()),
                     "mv_font_register_memory");
    }, nb::arg("family"), nb::arg("data"), "Make a font in memory usable as `family` in Font.");

    nb::class_<Font>(m, "Font", "A font family chain at one size (mv_font).")
        .def(nb::init<const std::string &, float, uint32_t, bool>(), nb::arg("family") = "", nb::arg("size") = 14.0f,
             nb::arg("weight") = 0U, nb::arg("italic") = false)
        .def_prop_ro("size", &Font::size)
        .def_prop_ro("metrics", &Font::metrics, "(ascent, descent, line_gap, line_height)")
        .def_prop_ro("families", &Font::families, "Names of the font files in use, the main one first.")
        .def("prefetch", [](Font &f) { check_result(mv_font_prefetch(f.get()), "mv_font_prefetch"); },
             "Start reading the font's files now, so its first frame does not wait for the disk.");

    nb::class_<TextLayout>(m, "TextLayout", "Shaped and wrapped text (mv_text_layout).")
        .def(nb::init<const std::string &, nb::object, float, uint32_t, float>(), nb::arg("text"), nb::arg("font"),
             nb::arg("max_width") = 0.0f, nb::arg("align") = 0U, nb::arg("line_spacing") = 0.0f)
        .def_prop_ro("width", [](const TextLayout &t) { return t.metrics().width; })
        .def_prop_ro("height", [](const TextLayout &t) { return t.metrics().height; })
        .def_prop_ro("line_count", [](const TextLayout &t) { return t.metrics().line_count; })
        .def_prop_ro("ascent", [](const TextLayout &t) { return t.metrics().ascent; })
        .def("hit_test", &TextLayout::hit_test, nb::arg("x"), nb::arg("y"), "The UTF-8 byte offset nearest a point.")
        .def("caret", &TextLayout::caret, nb::arg("offset"), "(x, y, width, height) of the caret at a byte offset.")
        .def("selection", &TextLayout::selection, nb::arg("start"), nb::arg("end"), "Rectangles covering a byte range.")
        .def("move_caret", &TextLayout::move_caret, nb::arg("offset"), nb::arg("motion"),
             "The byte offset after a CaretMotion.");

    nb::class_<Image>(m, "Image", "RGBA pixels for Canvas.draw_image.")
        .def(nb::init<const nb::bytes &, int32_t, int32_t>(), nb::arg("rgba"), nb::arg("width"), nb::arg("height"))
        .def("update", &Image::update, nb::arg("rgba"), "Replace the pixels (same size).")
        .def_prop_ro("width", &Image::width)
        .def_prop_ro("height", &Image::height);

    nb::class_<Canvas>(m, "Canvas", "Draws on a Window (mv_canvas).", nb::type_slots(canvas_slots))
        .def(nb::init<nb::object, uint32_t>(), nb::arg("window"), nb::arg("backend") = 0U)
        .def("destroy", &Canvas::destroy)
        .def_prop_ro("alive", &Canvas::alive)
        .def("set_damage", &Canvas::set_damage, nb::arg("damage").none())
        .def("begin", &Canvas::begin)
        .def("end", &Canvas::end, "Draw and present the recorded frame (GIL released).")
        .def("discard", &Canvas::discard)
        .def("clear", &Canvas::clear, nb::arg("color"))
        .def("fill_rect", &Canvas::fill_rect, nb::arg("x"), nb::arg("y"), nb::arg("width"), nb::arg("height"),
             nb::arg("color"), nb::arg("radius") = 0.0f)
        .def("fill_gradient", &Canvas::fill_gradient, nb::arg("x"), nb::arg("y"), nb::arg("width"), nb::arg("height"),
             nb::arg("start"), nb::arg("end"), nb::arg("stops"))
        .def("draw_shadow", &Canvas::draw_shadow, nb::arg("x"), nb::arg("y"), nb::arg("width"), nb::arg("height"),
             nb::arg("blur"), nb::arg("color"), nb::arg("offset") = std::make_pair(0.0f, 0.0f),
             nb::arg("radius") = 0.0f)
        .def("push_clip", &Canvas::push_clip, nb::arg("x"), nb::arg("y"), nb::arg("width"), nb::arg("height"))
        .def("pop_clip", &Canvas::pop_clip)
        .def("draw_text", &Canvas::draw_text, nb::arg("text"), nb::arg("x"), nb::arg("y"), nb::arg("font"),
             nb::arg("color"), nb::arg("max_width") = 0.0f, nb::arg("align") = 0U)
        .def("draw_layout", &Canvas::draw_layout, nb::arg("layout"), nb::arg("x"), nb::arg("y"), nb::arg("color"))
        .def("draw_image", &Canvas::draw_image, nb::arg("image"), nb::arg("x"), nb::arg("y"),
             nb::arg("opacity") = 1.0f)
        .def("trim", &Canvas::trim, "Free caches that only make later frames faster; call it when idle.")
        .def_prop_ro("last_present", &Canvas::last_present,
                     "When the last frame was shown, in seconds; only differences mean something.")
        .def_prop_ro("render_time", &Canvas::render_time,
                     "Seconds spent drawing the last frame, without waiting for its time.")
        .def_prop_ro("backend", &Canvas::backend)
        .def_prop_ro("description", &Canvas::description)
        .def_prop_ro("supports_transparency", &Canvas::transparent)
        .def("read_pixels", &Canvas::read_pixels, "(rgba, width, height), software renderer only.");

    nb::class_<LayoutNode>(m, "LayoutNode", "A flexbox or grid node (mv_layout_node).",
                           nb::type_slots(core_gc_slots<LayoutNode>()))
        .def(nb::init<const nb::dict &>(), nb::arg("fields"))
        .def("set_style", &LayoutNode::set_style, nb::arg("fields"))
        .def("set_tracks", &LayoutNode::set_tracks, nb::arg("axis"), nb::arg("tracks"))
        .def("set_measure", &LayoutNode::set_measure, nb::arg("measure").none())
        .def("insert", &LayoutNode::insert, nb::arg("child"), nb::arg("index") = -1)
        .def("remove", &LayoutNode::remove, nb::arg("child"))
        .def_prop_ro("children", &LayoutNode::children)
        .def_prop_ro("parent", &LayoutNode::parent, nb::rv_policy::reference)
        .def("mark_dirty", &LayoutNode::mark_dirty)
        .def("compute", &LayoutNode::compute, nb::arg("width").none() = nb::none(),
             nb::arg("height").none() = nb::none(), "Lay out the tree (GIL released).")
        .def_prop_ro("frame", &LayoutNode::frame, "(x, y, width, height) relative to the parent.");
}
