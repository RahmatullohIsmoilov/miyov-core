// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2), Phase 6: printing and print preview.
//
// Pages are drawn by the app (mv_print_page_fn) onto a headless software
// canvas, then handed to a Layer 1 print job (miyov/print.h) as images. The
// preview window renders only the page it shows, once per page and zoom,
// and frees the canvas right after: an open preview costs one page image of
// memory and nothing while idle.

#include <ui_internal.hpp>
#include <miyov_abi.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

namespace miyov::ui {

namespace {

struct Doc {
    std::string title;
    uint32_t page_count = 1;
    mv_print_page_fn draw_page = nullptr;
    void *userdata = nullptr;
    mv_print_result_fn on_done = nullptr;
    mv_print_job_desc job{};
    std::string printer;
    std::string output_file;
    float margin_mm = 15.0f;
};

bool copy_doc(const mv_ui_print_desc &d, Doc &out) {
    if (d.page_count == 0 || d.draw_page == nullptr) {
        return false;
    }
    out.title = d.title != nullptr ? d.title : "";
    out.page_count = d.page_count;
    out.draw_page = d.draw_page;
    out.userdata = d.userdata;
    out.on_done = d.on_done;
    if (d.job != nullptr) {
        if (!miyov::abi::read(d.job, out.job)) {
            return false;
        }
        out.printer = out.job.printer != nullptr ? out.job.printer : "";
        out.output_file = out.job.output_file != nullptr ? out.job.output_file : "";
    }
    out.job.struct_size = sizeof(mv_print_job_desc);
    out.job.title = nullptr;
    out.job.printer = nullptr;
    out.job.output_file = nullptr;
    out.margin_mm = d.margin_mm > 0.0f ? d.margin_mm : 15.0f;
    return std::isfinite(out.margin_mm) && out.margin_mm < 200.0f;
}

// The job description with the doc's strings (valid while `doc` lives).
mv_print_job_desc job_desc(const Doc &doc, float dpi) {
    mv_print_job_desc d = doc.job;
    d.title = doc.title.c_str();
    d.printer = doc.printer.empty() ? nullptr : doc.printer.c_str();
    d.output_file = doc.output_file.empty() ? nullptr : doc.output_file.c_str();
    d.dpi = dpi;
    return d;
}

struct PageGeometry {
    float width_pt = 595.0f;
    float height_pt = 842.0f;
    mv_rect content{};
};

PageGeometry geometry(const Doc &doc) {
    PageGeometry g;
    mv_print_job_desc d = job_desc(doc, 150.0f);
    mv_print_page_size s{};
    if (mv_print_page_pixels(&d, &s) == MV_OK) {
        g.width_pt = s.width_mm / 25.4f * 72.0f;
        g.height_pt = s.height_mm / 25.4f * 72.0f;
    }
    const float m = std::min(doc.margin_mm / 25.4f * 72.0f, std::min(g.width_pt, g.height_pt) / 3.0f);
    g.content = mv_rect{m, m, g.width_pt - 2.0f * m, g.height_pt - 2.0f * m};
    return g;
}

// Render one page at `scale` physical pixels per point. `out` gets RGBA.
mv_result render_page(App &app, const Doc &doc, uint32_t page, float scale, bool preview, std::vector<uint8_t> &out,
                      int32_t &w, int32_t &h) {
    const PageGeometry g = geometry(doc);
    w = std::max<int32_t>(1, static_cast<int32_t>(std::lround(g.width_pt * scale)));
    h = std::max<int32_t>(1, static_cast<int32_t>(std::lround(g.height_pt * scale)));
    mv_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    surface.kind = MV_SURFACE_HEADLESS;
    surface.pixel_width = w;
    surface.pixel_height = h;
    surface.dpi_scale = scale;
    mv_canvas_desc cd{};
    cd.struct_size = sizeof(cd);
    cd.backend = MV_RENDER_BACKEND_SOFTWARE;
    cd.surface = &surface;
    mv_canvas *canvas = nullptr;
    mv_result r = mv_canvas_create(&cd, &canvas);
    if (r != MV_OK) {
        return r;
    }
    mv_canvas_begin_frame(canvas, nullptr);
    mv_canvas_clear(canvas, mv_color{1.0f, 1.0f, 1.0f, 1.0f});
    mv_print_page_info info{};
    info.struct_size = sizeof(info);
    info.page = page;
    info.page_count = doc.page_count;
    info.width = g.width_pt;
    info.height = g.height_pt;
    info.scale = scale;
    info.content = g.content;
    info.text = app.text;
    info.preview = preview;
    const bool ok = doc.draw_page(canvas, &info, doc.userdata);
    mv_canvas_end_frame(canvas);
    if (!ok) {
        mv_canvas_destroy(canvas);
        return MV_ERROR_CANCELLED;
    }
    const uint8_t *px = nullptr;
    int32_t pw = 0;
    int32_t ph = 0;
    r = mv_canvas_read_pixels(canvas, &px, &pw, &ph);
    if (r == MV_OK) {
        try {
            out.assign(px, px + static_cast<size_t>(pw) * static_cast<size_t>(ph) * 4U);
            w = pw;
            h = ph;
        } catch (const std::bad_alloc &) {
            r = MV_ERROR_OUT_OF_MEMORY;
        }
    }
    mv_canvas_destroy(canvas);
    return r;
}

// Render pages [first, last] (1-based, 0 = all) into a job.
mv_result build_job(App &app, const Doc &doc, float dpi, uint32_t first, uint32_t last, mv_print_job **out) {
    *out = nullptr;
    mv_print_job_desc d = job_desc(doc, dpi);
    mv_print_job *job = nullptr;
    mv_result r = mv_print_job_create(&d, &job);
    if (r != MV_OK) {
        return r;
    }
    if (first == 0) {
        first = 1;
        last = doc.page_count;
    }
    last = std::min(std::max(last, first), doc.page_count);
    std::vector<uint8_t> pixels;
    for (uint32_t p = first; p <= last; ++p) {
        int32_t w = 0;
        int32_t h = 0;
        r = render_page(app, doc, p - 1, dpi / 72.0f, false, pixels, w, h);
        if (r == MV_OK) {
            r = mv_print_job_add_page(job, pixels.data(), w, h, w * 4);
        }
        if (r != MV_OK) {
            mv_print_job_destroy(job);
            return r;
        }
    }
    *out = job;
    return MV_OK;
}

// What a submitted job reports back to, while it is alive.
struct Pending {
    std::weak_ptr<int> app_life;
    App *app = nullptr;
    std::function<void(mv_result, const std::string &)> done;
};

void job_done(mv_result status, const char *detail, void *userdata) {
    std::unique_ptr<Pending> p(static_cast<Pending *>(userdata));
    if (!p->app_life.expired() && p->done) {
        p->done(status, detail != nullptr ? detail : "");
    }
}

mv_result submit(App &app, mv_print_job *job, std::function<void(mv_result, const std::string &)> done) {
    auto *p = new (std::nothrow) Pending();
    if (p == nullptr) {
        mv_print_job_destroy(job);
        return MV_ERROR_OUT_OF_MEMORY;
    }
    p->app_life = app.life_token;
    p->app = &app;
    p->done = std::move(done);
    const mv_result r = mv_print_job_submit(job, job_done, p);
    if (r != MV_OK) {
        delete p;
    }
    return r;
}

// ---- the preview window ------------------------------------------------------------------

constexpr float kZooms[] = {0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f, 3.0f};
constexpr int kZoomCount = static_cast<int>(sizeof(kZooms) / sizeof(kZooms[0]));

struct Preview : std::enable_shared_from_this<Preview> {
    App *app = nullptr;
    UiWindow *window = nullptr;
    Doc doc;
    uint32_t page = 0;
    int zoom = 2; // 100%
    bool finished = false;
    bool busy = false;
    std::vector<std::string> printers; // index 1.. of the dropdown
    mv_widget *printer = nullptr;
    mv_widget *copies = nullptr;
    mv_widget *orientation = nullptr;
    mv_widget *from = nullptr;
    mv_widget *to = nullptr;
    mv_widget *zoom_label = nullptr;
    mv_widget *image = nullptr;
    mv_widget *page_label = nullptr;
    mv_widget *status = nullptr;
    mv_widget *print_button = nullptr;
    uint32_t rendered_page = UINT32_MAX;
    int rendered_zoom = -1;
    float rendered_scale = 0.0f;
    bool rendered_landscape = false;
    std::vector<std::shared_ptr<void>> thunks; // callback state of the widgets

    bool landscape() const { return (doc.job.flags & MV_PRINT_LANDSCAPE) != 0U; }

    void set_status(const std::string &s) {
        if (status != nullptr) {
            mv_widget_set_text(status, s.c_str());
        }
    }

    void render() {
        if (finished || image == nullptr) {
            return;
        }
        const float scale = window->scale;
        if (rendered_page == page && rendered_zoom == zoom && rendered_scale == scale &&
            rendered_landscape == landscape()) {
            return;
        }
        const PageGeometry g = geometry(doc);
        const float z = kZooms[zoom];
        std::vector<uint8_t> pixels;
        int32_t w = 0;
        int32_t h = 0;
        const mv_result r = render_page(*app, doc, page, z * scale, true, pixels, w, h);
        if (r != MV_OK) {
            set_status("Could not draw the page.");
            return;
        }
        mv_image_set_pixels(image, w, h, w * 4, pixels.data(), false);
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_widget_get_layout_style(image, &st);
        st.width = mv_dimension{g.width_pt * z, MV_UNIT_POINTS};
        st.height = mv_dimension{g.height_pt * z, MV_UNIT_POINTS};
        st.flex_shrink = 0.0f;
        st.align_self = MV_ALIGN_CENTER;
        mv_widget_set_layout_style(image, &st);
        rendered_page = page;
        rendered_zoom = zoom;
        rendered_scale = scale;
        rendered_landscape = landscape();
        char label[96];
        std::snprintf(label, sizeof(label), "Page %u of %u", page + 1, doc.page_count);
        mv_widget_set_text(page_label, label);
        const std::string alt = std::string(label) + (doc.title.empty() ? "" : ", " + doc.title);
        mv_widget_set_accessible_label(image, alt.c_str());
        char zl[16];
        std::snprintf(zl, sizeof(zl), "%d%%", static_cast<int>(std::lround(z * 100.0f)));
        mv_widget_set_text(zoom_label, zl);
    }

    void go(long delta, bool absolute) {
        const long n = static_cast<long>(doc.page_count);
        long p = absolute ? delta : static_cast<long>(page) + delta;
        p = std::clamp(p, 0L, n - 1);
        if (static_cast<uint32_t>(p) != page) {
            page = static_cast<uint32_t>(p);
            render();
        }
    }

    void set_zoom(int z) {
        z = std::clamp(z, 0, kZoomCount - 1);
        if (z != zoom) {
            zoom = z;
            render();
        }
    }

    void finish(mv_result status_code) {
        if (finished) {
            return;
        }
        finished = true;
        if (window != nullptr && !window->closed) {
            window->on_close = nullptr;
            window->destroy_resources();
            try {
                app->closing_popouts.push_back(window);
            } catch (const std::bad_alloc &) {
            }
            mv_wake_event_loop();
        }
        if (doc.on_done != nullptr) {
            doc.on_done(static_cast<mv_app *>(app), status_code, doc.userdata);
        }
    }

    void start_print(const std::string &pdf_path) {
        const uint32_t first = static_cast<uint32_t>(mv_widget_get_value(from));
        const uint32_t last = static_cast<uint32_t>(mv_widget_get_value(to));
        const bool all = first <= 1 && last >= doc.page_count;
        doc.job.copies = static_cast<uint32_t>(std::max(1.0, mv_widget_get_value(copies)));
        const double sel = mv_widget_get_value(printer);
        doc.output_file = pdf_path;
        doc.printer.clear();
        if (pdf_path.empty() && sel >= 1.0 && static_cast<size_t>(sel) <= printers.size()) {
            doc.printer = printers[static_cast<size_t>(sel) - 1];
        }
        const float dpi = pdf_path.empty() ? (doc.job.dpi > 0.0f ? doc.job.dpi : 300.0f)
                                           : (doc.job.dpi > 0.0f ? doc.job.dpi : 150.0f);
        set_status("Preparing pages\xE2\x80\xA6");
        mv_ui_window_update(static_cast<mv_ui_window *>(window));
        mv_print_job *job = nullptr;
        mv_result r = build_job(*app, doc, dpi, all ? 0 : first, all ? 0 : last, &job);
        if (r != MV_OK) {
            set_status(r == MV_ERROR_CANCELLED ? "Printing stopped." : "Could not prepare the pages.");
            return;
        }
        busy = true;
        mv_widget_set_enabled(print_button, false);
        set_status(pdf_path.empty() ? "Sending to the printer\xE2\x80\xA6" : "Writing the PDF\xE2\x80\xA6");
        std::weak_ptr<Preview> weak = shared_from_this();
        r = submit(*app, job, [weak](mv_result status_code, const std::string &detail) {
            std::shared_ptr<Preview> self = weak.lock();
            if (!self || self->finished) {
                return;
            }
            self->busy = false;
            mv_widget_set_enabled(self->print_button, true);
            if (status_code == MV_OK) {
                self->finish(MV_OK);
            } else {
                self->set_status(detail.empty() ? std::string("Printing failed.") : detail);
            }
        });
        if (r != MV_OK) {
            busy = false;
            mv_widget_set_enabled(print_button, true);
            set_status(r == MV_ERROR_UNSUPPORTED ? "Printing is not available here." : "Printing failed.");
        }
    }

    void print() {
        if (busy || finished) {
            return;
        }
        if (mv_widget_get_value(printer) >= 1.0) {
            start_print(std::string());
            return;
        }
        if (!doc.output_file.empty()) {
            start_print(doc.output_file);
            return;
        }
        // Save as PDF: ask where.
        static const mv_file_filter kPdf[] = {{"PDF documents", "*.pdf"}};
        const std::string name = (doc.title.empty() ? std::string("Document") : doc.title) + ".pdf";
        mv_file_dialog_desc d{};
        d.struct_size = sizeof(d);
        d.kind = MV_FILE_DIALOG_SAVE;
        d.title = "Save as PDF";
        d.file_name = name.c_str();
        d.filters = kPdf;
        d.filter_count = 1;
        auto *weak = new (std::nothrow) std::weak_ptr<Preview>(shared_from_this());
        if (weak == nullptr) {
            return;
        }
        if (mv_ui_file_dialog_show(static_cast<mv_app *>(app), static_cast<mv_ui_window *>(window), &d,
                              [](const mv_dialog_result *res, void *u) {
                                  std::unique_ptr<std::weak_ptr<Preview>> wp(static_cast<std::weak_ptr<Preview> *>(u));
                                  std::shared_ptr<Preview> self = wp->lock();
                                  if (!self || self->finished || res->status != MV_OK || res->path_count == 0) {
                                      return;
                                  }
                                  std::string path = res->paths[0];
                                  if (path.size() < 4 || (path.compare(path.size() - 4, 4, ".pdf") != 0 &&
                                                          path.compare(path.size() - 4, 4, ".PDF") != 0)) {
                                      path += ".pdf";
                                  }
                                  self->start_print(path);
                              },
                              weak) != MV_OK) {
            delete weak;
        }
    }

    void system_dialog() {
        mv_print_dialog_desc d{};
        d.struct_size = sizeof(d);
        d.parent = mv_ui_window_native(static_cast<mv_ui_window *>(window));
        d.title = doc.title.c_str();
        d.page_count = doc.page_count;
        mv_print_job_desc initial = job_desc(doc, 0.0f);
        d.initial = &initial;
        initial.copies = static_cast<uint32_t>(std::max(1.0, mv_widget_get_value(copies)));
        auto *weak = new (std::nothrow) std::weak_ptr<Preview>(shared_from_this());
        if (weak == nullptr) {
            return;
        }
        if (mv_print_dialog_show(
                &d,
                [](mv_result st, const mv_print_job_desc *jd, uint32_t first, uint32_t last, void *u) {
                    std::unique_ptr<std::weak_ptr<Preview>> wp(static_cast<std::weak_ptr<Preview> *>(u));
                    std::shared_ptr<Preview> self = wp->lock();
                    if (!self || self->finished) {
                        return;
                    }
                    if (st == MV_ERROR_UNSUPPORTED) {
                        self->set_status("There is no system print dialog here.");
                        return;
                    }
                    if (st != MV_OK) {
                        return;
                    }
                    const std::string name = jd->printer != nullptr ? jd->printer : "";
                    size_t index = 0;
                    for (size_t i = 0; i < self->printers.size(); ++i) {
                        if (self->printers[i] == name) {
                            index = i + 1;
                        }
                    }
                    if (index == 0 && !name.empty()) {
                        self->printers.push_back(name);
                        mv_widget_add_item(self->printer, name.c_str());
                        index = self->printers.size();
                    }
                    mv_widget_set_value(self->printer, static_cast<double>(index));
                    mv_widget_set_value(self->copies, static_cast<double>(std::max<uint32_t>(jd->copies, 1)));
                    self->set_landscape((jd->flags & MV_PRINT_LANDSCAPE) != 0U);
                    mv_widget_set_value(self->from, first == 0 ? 1.0 : static_cast<double>(first));
                    mv_widget_set_value(self->to, last == 0 ? static_cast<double>(self->doc.page_count)
                                                            : static_cast<double>(last));
                    self->print();
                },
                weak) != MV_OK) {
            delete weak;
        }
    }

    void set_landscape(bool on) {
        if (on == landscape()) {
            return;
        }
        if (on) {
            doc.job.flags |= MV_PRINT_LANDSCAPE;
        } else {
            doc.job.flags &= ~static_cast<uint32_t>(MV_PRINT_LANDSCAPE);
        }
        mv_widget_set_value(orientation, on ? 1.0 : 0.0);
        render();
    }
};

mv_widget *add(mv_widget *parent, uint32_t kind, const char *text = nullptr) {
    mv_widget *w = nullptr;
    if (parent == nullptr || mv_widget_create(parent, kind, &w) != MV_OK) {
        return nullptr;
    }
    if (text != nullptr) {
        mv_widget_set_text(w, text);
    }
    return w;
}

void on(mv_widget *w, uint32_t signal, Preview *p, void (*fn)(Preview &, mv_widget *)) {
    if (w == nullptr) {
        return;
    }
    struct Thunk {
        Preview *p;
        void (*fn)(Preview &, mv_widget *);
    };
    // The thunk lives as long as the preview.
    auto thunk = std::make_shared<Thunk>(Thunk{p, fn});
    p->thunks.push_back(thunk);
    mv_widget_connect(
        w, signal, [](mv_widget *src, uint32_t, void *u) {
            auto *t = static_cast<Thunk *>(u);
            t->fn(*t->p, src);
        },
        thunk.get(), nullptr);
}

void add_printer(const char *name, bool, void *userdata) {
    static_cast<std::vector<std::string> *>(userdata)->emplace_back(name);
}

} // namespace

} // namespace miyov::ui

using miyov::ui::App;
using miyov::ui::UiWindow;

extern "C" {

mv_result mv_ui_print(mv_app *app, const mv_ui_print_desc *desc) {
    mv_ui_print_desc given;
    if (!miyov::abi::read(desc, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    desc = &given;
    if (app == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    auto doc = std::make_shared<miyov::ui::Doc>();
    if (!miyov::ui::copy_doc(*desc, *doc)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    const float dpi = doc->job.dpi > 0.0f ? doc->job.dpi : (doc->output_file.empty() ? 300.0f : 150.0f);
    mv_print_job *job = nullptr;
    mv_result r = miyov::ui::build_job(*app, *doc, dpi, 0, 0, &job);
    if (r != MV_OK) {
        return r;
    }
    App *a = app;
    return miyov::ui::submit(*app, job, [doc, a](mv_result status, const std::string &) {
        if (doc->on_done != nullptr) {
            doc->on_done(static_cast<mv_app *>(a), status, doc->userdata);
        }
    });
}

mv_result mv_ui_print_preview(mv_ui_window *owner, const mv_ui_print_desc *desc, mv_ui_window **out_window) {
    if (out_window != nullptr) {
        *out_window = nullptr;
    }
    mv_ui_print_desc given;
    if (!miyov::abi::read(desc, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    desc = &given;
    if (owner == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    App &app = owner->app;
    auto p = std::make_shared<miyov::ui::Preview>();
    if (!miyov::ui::copy_doc(*desc, p->doc)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    p->app = &app;
    const std::string title = "Print preview" + (p->doc.title.empty() ? std::string() : " \xE2\x80\x93 " + p->doc.title);
    mv_ui_window_desc d{};
    d.struct_size = sizeof(d);
    d.title = title.c_str();
    d.width = 960;
    d.height = 760;
    d.flags = MV_WINDOW_RESIZABLE;
    d.chrome = owner->chrome;
    mv_ui_window *win = nullptr;
    const mv_result r = mv_ui_window_create(static_cast<mv_app *>(&app), &d, &win);
    if (r != MV_OK) {
        return r;
    }
    mv_ui_window_set_owner(win, owner);
    UiWindow *w = win;
    p->window = w;
    w->attachment = p;
    using miyov::ui::add;
    using miyov::ui::on;
    using miyov::ui::Preview;
    mv_widget *root = mv_ui_window_root(win);
    {
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_widget_get_layout_style(root, &st);
        st.align_items = MV_ALIGN_STRETCH;
        st.row_gap = 4.0f;
        mv_widget_set_layout_style(root, &st);
    }
    mv_widget *bar = add(root, MV_WIDGET_TOOLBAR);
    {
        // One row when it fits; otherwise the controls wrap onto more rows
        // (long printer names, large text, a narrow window) rather than run
        // past the window's right edge, out of reach of the mouse.
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_widget_get_layout_style(bar, &st);
        st.wrap = MV_FLEX_WRAP;
        st.row_gap = 4.0f;
        mv_widget_set_layout_style(bar, &st);
    }
    add(bar, MV_WIDGET_LABEL, "Printer");
    p->printer = add(bar, MV_WIDGET_DROPDOWN);
    mv_widget_set_accessible_label(p->printer, "Printer");
    mv_widget_add_item(p->printer, "Save as PDF\xE2\x80\xA6");
    mv_print_enumerate_printers(miyov::ui::add_printer, &p->printers);
    size_t initial = 0;
    for (size_t i = 0; i < p->printers.size(); ++i) {
        mv_widget_add_item(p->printer, p->printers[i].c_str());
        if (p->printers[i] == p->doc.printer || (initial == 0 && p->doc.printer.empty() && p->doc.output_file.empty())) {
            initial = i + 1;
        }
    }
    mv_widget_set_value(p->printer, static_cast<double>(initial));
    add(bar, MV_WIDGET_LABEL, "Copies");
    p->copies = add(bar, MV_WIDGET_SPIN_BOX, "Copies");
    mv_widget_set_range(p->copies, 1.0, 999.0, 1.0);
    mv_widget_set_value(p->copies, static_cast<double>(p->doc.job.copies == 0 ? 1U : p->doc.job.copies));
    p->orientation = add(bar, MV_WIDGET_DROPDOWN);
    mv_widget_set_accessible_label(p->orientation, "Orientation");
    mv_widget_add_item(p->orientation, "Portrait");
    mv_widget_add_item(p->orientation, "Landscape");
    mv_widget_set_value(p->orientation, p->landscape() ? 1.0 : 0.0);
    add(bar, MV_WIDGET_LABEL, "Pages");
    p->from = add(bar, MV_WIDGET_SPIN_BOX, "First page");
    p->to = add(bar, MV_WIDGET_SPIN_BOX, "Last page");
    mv_widget_set_range(p->from, 1.0, static_cast<double>(p->doc.page_count), 1.0);
    mv_widget_set_range(p->to, 1.0, static_cast<double>(p->doc.page_count), 1.0);
    mv_widget_set_value(p->from, 1.0);
    mv_widget_set_value(p->to, static_cast<double>(p->doc.page_count));
    add(bar, MV_WIDGET_SEPARATOR);
    mv_widget *zoom_out = add(bar, MV_WIDGET_BUTTON, "\xE2\x88\x92");
    mv_widget_set_accessible_label(zoom_out, "Zoom out");
    p->zoom_label = add(bar, MV_WIDGET_LABEL, "100%");
    mv_widget *zoom_in = add(bar, MV_WIDGET_BUTTON, "+");
    mv_widget_set_accessible_label(zoom_in, "Zoom in");
    add(bar, MV_WIDGET_SEPARATOR);
    mv_widget *sys = add(bar, MV_WIDGET_BUTTON, "System dialog\xE2\x80\xA6");
    p->print_button = add(bar, MV_WIDGET_BUTTON, "Print");
    mv_widget *close = add(bar, MV_WIDGET_BUTTON, "Close");

    mv_widget *scroll = add(root, MV_WIDGET_SCROLL_VIEW);
    if (scroll != nullptr) {
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_widget_get_layout_style(scroll, &st);
        st.flex_grow = 1.0f;
        st.flex_shrink = 1.0f;
        st.flex_basis = mv_dimension{0.0f, MV_UNIT_POINTS};
        st.align_items = MV_ALIGN_CENTER;
        st.padding = mv_edges{16.0f, 16.0f, 16.0f, 16.0f};
        mv_widget_set_layout_style(scroll, &st);
    }
    p->image = add(scroll, MV_WIDGET_IMAGE);
    mv_image_set_fit(p->image, MV_IMAGE_FIT_STRETCH);
    mv_widget *footer = add(root, MV_WIDGET_STATUS_BAR);
    mv_widget *prev = add(footer, MV_WIDGET_BUTTON, "Previous");
    p->page_label = add(footer, MV_WIDGET_LABEL, "");
    mv_widget *next = add(footer, MV_WIDGET_BUTTON, "Next");
    p->status = add(footer, MV_WIDGET_LABEL, "");
    if (bar == nullptr || p->image == nullptr || p->print_button == nullptr || p->status == nullptr) {
        mv_ui_window_destroy(win);
        return MV_ERROR_OUT_OF_MEMORY;
    }
    Preview *raw = p.get();
    on(zoom_out, MV_WIDGET_EVENT_ACTIVATE, raw, [](Preview &s, mv_widget *) { s.set_zoom(s.zoom - 1); });
    on(zoom_in, MV_WIDGET_EVENT_ACTIVATE, raw, [](Preview &s, mv_widget *) { s.set_zoom(s.zoom + 1); });
    on(prev, MV_WIDGET_EVENT_ACTIVATE, raw, [](Preview &s, mv_widget *) { s.go(-1, false); });
    on(next, MV_WIDGET_EVENT_ACTIVATE, raw, [](Preview &s, mv_widget *) { s.go(1, false); });
    on(p->print_button, MV_WIDGET_EVENT_ACTIVATE, raw, [](Preview &s, mv_widget *) { s.print(); });
    on(sys, MV_WIDGET_EVENT_ACTIVATE, raw, [](Preview &s, mv_widget *) { s.system_dialog(); });
    on(close, MV_WIDGET_EVENT_ACTIVATE, raw, [](Preview &s, mv_widget *) { s.finish(MV_ERROR_CANCELLED); });
    on(p->orientation, MV_WIDGET_EVENT_CHANGE, raw,
       [](Preview &s, mv_widget *src) { s.set_landscape(mv_widget_get_value(src) >= 1.0); });
    struct Key {
        uint32_t key;
        uint32_t mods;
        bool (*fn)(mv_ui_window *, uint32_t, void *);
    };
    const Key keys[] = {
        {MV_KEY_PAGE_DOWN, 0, [](mv_ui_window *, uint32_t, void *u) { static_cast<Preview *>(u)->go(1, false); return true; }},
        {MV_KEY_PAGE_UP, 0, [](mv_ui_window *, uint32_t, void *u) { static_cast<Preview *>(u)->go(-1, false); return true; }},
        {MV_KEY_HOME, MV_MOD_CTRL, [](mv_ui_window *, uint32_t, void *u) { static_cast<Preview *>(u)->go(0, true); return true; }},
        {MV_KEY_END, MV_MOD_CTRL, [](mv_ui_window *, uint32_t, void *u) {
             auto *s = static_cast<Preview *>(u);
             s->go(static_cast<long>(s->doc.page_count) - 1, true);
             return true;
         }},
        {MV_KEY_P, MV_MOD_CTRL, [](mv_ui_window *, uint32_t, void *u) { static_cast<Preview *>(u)->print(); return true; }},
        {MV_KEY_EQUAL, MV_MOD_CTRL, [](mv_ui_window *, uint32_t, void *u) {
             auto *s = static_cast<Preview *>(u);
             s->set_zoom(s->zoom + 1);
             return true;
         }},
        {MV_KEY_EQUAL, MV_MOD_CTRL | MV_MOD_SHIFT, [](mv_ui_window *, uint32_t, void *u) {
             auto *s = static_cast<Preview *>(u);
             s->set_zoom(s->zoom + 1);
             return true;
         }},
        {MV_KEY_KP_ADD, MV_MOD_CTRL, [](mv_ui_window *, uint32_t, void *u) {
             auto *s = static_cast<Preview *>(u);
             s->set_zoom(s->zoom + 1);
             return true;
         }},
        {MV_KEY_MINUS, MV_MOD_CTRL, [](mv_ui_window *, uint32_t, void *u) {
             auto *s = static_cast<Preview *>(u);
             s->set_zoom(s->zoom - 1);
             return true;
         }},
        {MV_KEY_KP_SUBTRACT, MV_MOD_CTRL, [](mv_ui_window *, uint32_t, void *u) {
             auto *s = static_cast<Preview *>(u);
             s->set_zoom(s->zoom - 1);
             return true;
         }},
        {MV_KEY_ESCAPE, 0, [](mv_ui_window *, uint32_t, void *u) {
             static_cast<Preview *>(u)->finish(MV_ERROR_CANCELLED);
             return true;
         }},
    };
    for (const Key &k : keys) {
        mv_ui_window_add_shortcut(win, k.key, k.mods, k.fn, raw, nullptr);
    }
    w->on_close = [raw] { raw->finish(MV_ERROR_CANCELLED); };
    raw->render();
    mv_ui_window_show(win);
    mv_widget_focus(p->print_button);
    if (out_window != nullptr) {
        *out_window = win;
    }
    return MV_OK;
}

} // extern "C"
