// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Phase 6 for `import vexel.core` (Library mode): the desktop's appearance
// (accent color, light / dark, reduced motion), opening links, watching
// files (Python hot reload uses it) and print jobs (PDF or a printer).
// Included by core_module.cpp inside its anonymous namespace. Callbacks
// run on the UI thread from poll_events / wait_events (or App.run), with
// the GIL taken; errors are re-raised from the next poll.

nb::dict appearance_dict(const vx_appearance &a) {
    nb::dict d;
    if (a.has_accent) {
        d["accent"] = std::make_tuple(a.accent.r, a.accent.g, a.accent.b);
    } else {
        d["accent"] = nb::none();
    }
    d["color_scheme"] = a.color_scheme;
    d["reduced_motion"] = a.reduced_motion;
    return d;
}

vx_appearance appearance_from(const nb::dict &d) {
    vx_appearance a{};
    a.struct_size = sizeof(a);
    if (d.contains("accent") && !d["accent"].is_none()) {
        const auto c = nb::cast<std::tuple<float, float, float>>(d["accent"]);
        a.has_accent = true;
        a.accent = vx_color{std::get<0>(c), std::get<1>(c), std::get<2>(c), 1.0f};
    }
    if (d.contains("color_scheme")) {
        a.color_scheme = nb::cast<uint32_t>(d["color_scheme"]);
    }
    if (d.contains("reduced_motion")) {
        a.reduced_motion = nb::cast<bool>(d["reduced_motion"]);
    }
    return a;
}

// Callables kept by watch id until removed. Never destroyed at exit (they
// hold Python objects; see pending_error).
std::unordered_map<uint32_t, std::unique_ptr<HeldCallable>> &appearance_watchers() {
    static auto *m = new std::unordered_map<uint32_t, std::unique_ptr<HeldCallable>>();
    return *m;
}
std::unordered_map<uint32_t, std::unique_ptr<HeldCallable>> &file_watchers() {
    static auto *m = new std::unordered_map<uint32_t, std::unique_ptr<HeldCallable>>();
    return *m;
}

void appearance_trampoline(const vx_appearance *a, void *userdata) {
    auto *held = static_cast<HeldCallable *>(userdata);
    guarded([&] { held->get()(appearance_dict(*a)); });
}

void file_watch_trampoline(const char *path, void *userdata) {
    auto *held = static_cast<HeldCallable *>(userdata);
    guarded([&] { held->get()(std::string(path != nullptr ? path : "")); });
}

void printer_trampoline(const char *name, bool is_default, void *userdata) {
    auto *out = static_cast<std::vector<std::pair<std::string, bool>> *>(userdata);
    out->emplace_back(name != nullptr ? name : "", is_default);
}

void print_done_trampoline(vx_result status, const char *detail, void *userdata) {
    std::unique_ptr<HeldCallable> held(static_cast<HeldCallable *>(userdata));
    if (held->get().is_none()) {
        return;
    }
    guarded([&] { held->get()(static_cast<int32_t>(status), std::string(detail != nullptr ? detail : "")); });
}

struct JobStrings {
    std::string title;
    std::string printer;
    std::string output;
};

vx_print_job_desc job_desc(JobStrings &s, const std::string &title, std::optional<std::string> printer,
                           std::optional<std::string> output_file, float paper_w, float paper_h, float dpi,
                           uint32_t copies, bool landscape, bool grayscale) {
    s.title = title;
    s.printer = printer.value_or("");
    s.output = output_file.value_or("");
    vx_print_job_desc d{};
    d.struct_size = sizeof(d);
    d.title = s.title.c_str();
    d.printer = s.printer.empty() ? nullptr : s.printer.c_str();
    d.output_file = s.output.empty() ? nullptr : s.output.c_str();
    d.paper_width_mm = paper_w;
    d.paper_height_mm = paper_h;
    d.dpi = dpi;
    d.copies = copies;
    d.flags = (landscape ? static_cast<uint32_t>(VX_PRINT_LANDSCAPE) : 0U) |
              (grayscale ? static_cast<uint32_t>(VX_PRINT_GRAYSCALE) : 0U);
    return d;
}

// A print job: add RGBA pages, then write_pdf() or submit().
class PrintJob {
  public:
    PrintJob(const std::string &title, std::optional<std::string> printer, std::optional<std::string> output_file,
             float paper_w, float paper_h, float dpi, uint32_t copies, bool landscape, bool grayscale) {
        const vx_print_job_desc d =
            job_desc(strings_, title, std::move(printer), std::move(output_file), paper_w, paper_h, dpi, copies,
                     landscape, grayscale);
        check_result(vx_print_job_create(&d, &job_), "vx_print_job_create");
        check_result(vx_print_page_pixels(&d, &size_), "vx_print_page_pixels");
    }
    ~PrintJob() {
        if (job_ != nullptr) {
            vx_print_job_destroy(job_);
        }
    }
    PrintJob(const PrintJob &) = delete;
    PrintJob &operator=(const PrintJob &) = delete;

    vx_print_job *get() const {
        if (job_ == nullptr) {
            throw std::runtime_error("this print job was submitted");
        }
        return job_;
    }
    std::pair<int32_t, int32_t> page_pixels() const { return {size_.width_px, size_.height_px}; }
    void add_page(const nb::bytes &rgba, int32_t width, int32_t height, int32_t stride) {
        if (stride <= 0) {
            stride = width * 4;
        }
        if (width <= 0 || height <= 0 || rgba.size() < static_cast<size_t>(stride) * static_cast<size_t>(height)) {
            throw nb::value_error("add_page: data is smaller than stride * height");
        }
        check_result(vx_print_job_add_page(get(), rgba.c_str(), width, height, stride), "vx_print_job_add_page");
    }
    uint32_t page_count() const { return vx_print_job_page_count(get()); }
    void write_pdf(const std::string &path) {
        vx_print_job *j = get();
        vx_result r = VX_OK;
        {
            nb::gil_scoped_release release; // compresses every page
            r = vx_print_job_write_pdf(j, path.c_str());
        }
        check_result(r, "vx_print_job_write_pdf");
    }
    void submit(nb::object done) {
        vx_print_job *j = get();
        auto held = std::make_unique<HeldCallable>(done);
        check_result(vx_print_job_submit(j, print_done_trampoline, held.get()), "vx_print_job_submit");
        held.release(); // freed by the trampoline
        job_ = nullptr; // consumed
    }

  private:
    JobStrings strings_;
    vx_print_job *job_ = nullptr;
    vx_print_page_size size_{};
};

void register_core_phase6(nb::module_ &m) {
    set_constants(m, "ColorScheme", "Desktop color scheme (enum vx_appearance_scheme).",
                  {{"NO_PREFERENCE", VX_APPEARANCE_SCHEME_NO_PREFERENCE},
                   {"DARK", VX_APPEARANCE_SCHEME_DARK},
                   {"LIGHT", VX_APPEARANCE_SCHEME_LIGHT}});
    m.def("appearance", [] {
        vx_appearance a{};
        a.struct_size = sizeof(a);
        check_result(vx_desktop_get_appearance(&a), "vx_desktop_get_appearance");
        return appearance_dict(a);
    }, "The desktop's accent (r, g, b) or None, color_scheme and reduced_motion.");
    m.def("watch_appearance", [](nb::object fn) {
        auto held = std::make_unique<HeldCallable>(fn);
        uint32_t id = 0;
        check_result(vx_desktop_watch_appearance(appearance_trampoline, held.get(), &id),
                     "vx_desktop_watch_appearance");
        appearance_watchers()[id] = std::move(held);
        return id;
    }, "fn(appearance: dict) whenever the desktop's appearance changes; returns a watch id.");
    m.def("unwatch_appearance", [](uint32_t id) {
        check_result(vx_desktop_unwatch_appearance(id), "vx_desktop_unwatch_appearance");
        appearance_watchers().erase(id);
    });
    m.def("simulate_appearance", [](std::optional<nb::dict> d) {
        if (!d) {
            check_result(vx_desktop_simulate_appearance(nullptr), "vx_desktop_simulate_appearance");
        } else {
            const vx_appearance a = appearance_from(*d);
            check_result(vx_desktop_simulate_appearance(&a), "vx_desktop_simulate_appearance");
        }
        raise_pending();
    }, nb::arg("appearance").none(), "Tests: report this appearance to the watchers (None ends it).");
    m.def("open_url", [](const std::string &url) {
        check_result(vx_desktop_open_url(url.c_str()), "vx_desktop_open_url");
    }, "Open an http(s), file or mailto URL with the desktop's handler.");
    m.def("file_watch_add", [](const std::string &path, nb::object fn) {
        auto held = std::make_unique<HeldCallable>(fn);
        uint32_t id = 0;
        check_result(vx_file_watch_add(path.c_str(), file_watch_trampoline, held.get(), &id), "vx_file_watch_add");
        file_watchers()[id] = std::move(held);
        return id;
    }, nb::arg("path"), nb::arg("callback"),
       "callback(path) on the UI thread after the file or folder changed (coalesced); returns a watch id.");
    m.def("file_watch_remove", [](uint32_t id) {
        check_result(vx_file_watch_remove(id), "vx_file_watch_remove");
        file_watchers().erase(id);
    });
    m.def("file_watch_count", [] { return vx_file_watch_count(); });
    m.def("printers", [] {
        std::vector<std::pair<std::string, bool>> out;
        vx_result r = VX_OK;
        {
            nb::gil_scoped_release release; // lpstat can take a moment
            r = vx_print_enumerate_printers(printer_trampoline, &out);
        }
        if (r == VX_ERROR_UNSUPPORTED) {
            out.clear();
        } else {
            check_result(r, "vx_print_enumerate_printers");
        }
        return out;
    }, "[(name, is_default)], default first; [] without a print system.");
    m.def("print_dpi_size", [](float paper_w, float paper_h, float dpi, bool landscape) {
        JobStrings s;
        const vx_print_job_desc d = job_desc(s, "", std::nullopt, std::nullopt, paper_w, paper_h, dpi, 1, landscape, false);
        vx_print_page_size ps{};
        check_result(vx_print_page_pixels(&d, &ps), "vx_print_page_pixels");
        return std::make_pair(ps.width_px, ps.height_px);
    }, nb::arg("paper_width_mm") = 0.0f, nb::arg("paper_height_mm") = 0.0f, nb::arg("dpi") = 0.0f,
       nb::arg("landscape") = false, "Page image size in pixels for that paper and resolution.");

    nb::class_<PrintJob>(m, "PrintJob", "Pages of RGBA pixels sent to a printer or written as PDF (vx_print_job).")
        .def(nb::init<const std::string &, std::optional<std::string>, std::optional<std::string>, float, float, float,
                      uint32_t, bool, bool>(),
             nb::arg("title") = "", nb::arg("printer") = nb::none(), nb::arg("output_file") = nb::none(),
             nb::arg("paper_width_mm") = 0.0f, nb::arg("paper_height_mm") = 0.0f, nb::arg("dpi") = 0.0f,
             nb::arg("copies") = 1U, nb::arg("landscape") = false, nb::arg("grayscale") = false)
        .def_prop_ro("page_pixels", &PrintJob::page_pixels, "(width, height) that fill the paper.")
        .def("add_page", &PrintJob::add_page, nb::arg("rgba"), nb::arg("width"), nb::arg("height"),
             nb::arg("stride") = 0)
        .def_prop_ro("page_count", &PrintJob::page_count)
        .def("write_pdf", &PrintJob::write_pdf, "Write the pages as PDF now (GIL released).")
        .def("submit", &PrintJob::submit, nb::arg("done") = nb::none(),
             "Print (or write output_file) on a helper thread; done(status, detail) on the UI thread.");
}
