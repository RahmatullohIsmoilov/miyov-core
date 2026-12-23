// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-render SOFTWARE backend: Blend2D CPU rasterizer (premultiplied
// BGRA32, analytic anti-aliasing) drawing into a persistent image. Only the
// damage rect is redrawn and presented:
//
//   headless : nothing to present; mv_canvas_read_pixels() reads the image.
//   X11      : XPutImage of the damage rect into a server-side pixmap, then
//              one XCopyArea to the window (no torn frames; 32-bit ARGB
//              visuals included).
//   Wayland  : wl_shm buffers; each buffer tracks the region that went stale
//              while the compositor held it, so a present copies only
//              (damage | stale) instead of the whole frame.
//   Win32    : GDI StretchDIBits clipped to the damage rect (fallback when
//              Direct2D is unavailable).
//
// This is the Linux path when Vulkan is unavailable (VMs, old GPUs, CPU-only
// Vulkan drivers) and the backend the unit tests compare pixels against.

#include "render_impl.hpp"
#include "shadow.hpp"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <blend2d/blend2d.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define MV_SOFTWARE_SSE2 1
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <new>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#if defined(MIYOV_HAVE_X11)
#include "linux/x11_dyn.hpp"
#endif

#if defined(MIYOV_HAVE_WAYLAND)
#include "linux/wayland_dyn.hpp"

#include <sys/mman.h>
#include <unistd.h>
#endif

namespace miyov::render {
namespace {

constexpr double kPi = 3.14159265358979323846;

mv_irect intersect(const mv_irect &a, const mv_irect &b) {
    const int32_t x0 = std::max(a.x, b.x);
    const int32_t y0 = std::max(a.y, b.y);
    const int32_t x1 = std::min(a.x + a.width, b.x + b.width);
    const int32_t y1 = std::min(a.y + a.height, b.y + b.height);
    return mv_irect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

[[maybe_unused]] mv_irect unite(const mv_irect &a, const mv_irect &b) {
    if (a.width <= 0 || a.height <= 0) {
        return b;
    }
    if (b.width <= 0 || b.height <= 0) {
        return a;
    }
    const int32_t x0 = std::min(a.x, b.x);
    const int32_t y0 = std::min(a.y, b.y);
    const int32_t x1 = std::max(a.x + a.width, b.x + b.width);
    const int32_t y1 = std::max(a.y + a.height, b.y + b.height);
    return mv_irect{x0, y0, x1 - x0, y1 - y0};
}

BLRgba to_bl(const mv_color &c) { return BLRgba(c.r, c.g, c.b, c.a); }

BLRgba64 to_bl64(const mv_color &c) {
    auto q = [](float v) { return static_cast<uint32_t>(std::lround(v * 65535.0f)); };
    return BLRgba64(q(c.r), q(c.g), q(c.b), q(c.a));
}

// ---- presenters ------------------------------------------------------------

class Presenter {
  public:
    Presenter() = default;
    Presenter(const Presenter &) = delete;
    Presenter &operator=(const Presenter &) = delete;
    virtual ~Presenter() = default;
    virtual const char *name() const = 0;
    virtual mv_result present(const BLImageData &image, const mv_irect &damage) = 0;
    virtual void resized() {}
    virtual bool transparent() const { return false; }
};

#if defined(MIYOV_HAVE_X11)
class X11Presenter final : public Presenter {
  public:
    X11Presenter(Display *d, Window w) : display_(d), window_(w) {}
    ~X11Presenter() override {
        if (back_ != 0) {
            XFreePixmap(display_, back_);
        }
        if (gc_ != nullptr) {
            XFreeGC(display_, gc_);
        }
    }
    mv_result init() {
        if (!dyn::x11.load()) {
            return MV_ERROR_PLATFORM;
        }
        XWindowAttributes attrs{};
        if (XGetWindowAttributes(display_, window_, &attrs) == 0) {
            return MV_ERROR_PLATFORM;
        }
        if (attrs.depth != 24 && attrs.depth != 32) {
            return MV_ERROR_UNSUPPORTED; // 16-bit or paletted visuals
        }
        visual_ = attrs.visual;
        depth_ = attrs.depth;
        gc_ = XCreateGC(display_, window_, 0, nullptr);
        return gc_ != nullptr ? MV_OK : MV_ERROR_PLATFORM;
    }
    const char *name() const override { return "software (blend2d, x11)"; }
    bool transparent() const override { return depth_ == 32; }
    mv_result present(const BLImageData &image, const mv_irect &d) override {
        XImage *xi = XCreateImage(display_, visual_, static_cast<unsigned>(depth_), ZPixmap, 0,
                                  static_cast<char *>(image.pixel_data),
                                  static_cast<unsigned>(image.size.w),
                                  static_cast<unsigned>(image.size.h), 32,
                                  static_cast<int>(image.stride));
        if (xi == nullptr) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        xi->byte_order = LSBFirst; // BGRA in memory
        // Into a pixmap in the X server first, then one XCopyArea onto the
        // window. Xlib splits a large XPutImage into several requests (the
        // server's maximum request size), and the window would show the
        // frame half updated between them: a torn frame, for a person and
        // for anything reading the screen. The copy is a single request,
        // so the window goes from one whole frame to the next.
        if (back_ == 0 || back_w_ != image.size.w || back_h_ != image.size.h) {
            if (back_ != 0) {
                XFreePixmap(display_, back_);
            }
            back_ = XCreatePixmap(display_, window_, static_cast<unsigned>(image.size.w),
                                  static_cast<unsigned>(image.size.h), static_cast<unsigned>(depth_));
            back_w_ = image.size.w;
            back_h_ = image.size.h;
        }
        const Drawable target = back_ != 0 ? back_ : window_;
        XPutImage(display_, target, gc_, xi, d.x, d.y, d.x, d.y, static_cast<unsigned>(d.width),
                  static_cast<unsigned>(d.height));
        if (back_ != 0) {
            XCopyArea(display_, back_, window_, gc_, d.x, d.y, static_cast<unsigned>(d.width),
                      static_cast<unsigned>(d.height), d.x, d.y);
        }
        xi->data = nullptr; // owned by Blend2D
        XDestroyImage(xi);
        XFlush(display_);
        return MV_OK;
    }

  private:
    Display *display_;
    Window window_;
    Visual *visual_ = nullptr;
    int depth_ = 24;
    GC gc_ = nullptr;
    Pixmap back_ = 0; // the frame in the X server, copied to the window at once
    int back_w_ = 0;
    int back_h_ = 0;
};
#endif

#if defined(MIYOV_HAVE_WAYLAND)
class WaylandPresenter final : public Presenter {
  public:
    WaylandPresenter(wl_display *d, wl_surface *s, bool transparent)
        : display_(d), surface_(s), transparent_(transparent) {}

    // Without the library nothing was created, and nothing is called here.
    ~WaylandPresenter() override {
        buffers_.clear();
        if (shm_ != nullptr) {
            wl_shm_destroy(shm_);
        }
        if (registry_ != nullptr) {
            wl_registry_destroy(registry_);
        }
        if (queue_ != nullptr) {
            wl_event_queue_destroy(queue_);
        }
    }

    mv_result init() {
        if (!dyn::wayland.load()) {
            return MV_ERROR_PLATFORM;
        }
        queue_ = wl_display_create_queue(display_);
        if (queue_ == nullptr) {
            return MV_ERROR_PLATFORM;
        }
        // Bind wl_shm on a private queue so miyov-window's dispatch never
        // sees our buffer events and we never dispatch its events.
        auto *wrapper = static_cast<wl_display *>(wl_proxy_create_wrapper(display_));
        if (wrapper == nullptr) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(wrapper), queue_);
        registry_ = wl_display_get_registry(wrapper);
        wl_proxy_wrapper_destroy(wrapper);
        static const wl_registry_listener listener = {
            .global =
                [](void *data, wl_registry *r, uint32_t name, const char *iface, uint32_t) {
                    auto *self = static_cast<WaylandPresenter *>(data);
                    if (std::strcmp(iface, wl_shm_interface.name) == 0 && self->shm_ == nullptr) {
                        self->shm_ = static_cast<wl_shm *>(wl_registry_bind(r, name, &wl_shm_interface, 1));
                    }
                },
            .global_remove = [](void *, wl_registry *, uint32_t) {},
        };
        wl_registry_add_listener(registry_, &listener, this);
        if (wl_display_roundtrip_queue(display_, queue_) < 0 || shm_ == nullptr) {
            return MV_ERROR_UNSUPPORTED;
        }
        return MV_OK;
    }

    const char *name() const override { return "software (blend2d, wayland shm)"; }
    bool transparent() const override { return transparent_; }

    void resized() override { buffers_.clear(); }

    mv_result present(const BLImageData &image, const mv_irect &damage) override {
        wl_display_dispatch_queue_pending(display_, queue_);
        const int w = image.size.w;
        const int h = image.size.h;
        Buffer *target = acquire(w, h);
        if (target == nullptr) {
            // Every buffer is still held: let the compositor answer once.
            if (wl_display_roundtrip_queue(display_, queue_) < 0) {
                return MV_ERROR_PLATFORM;
            }
            target = acquire(w, h);
        }
        if (target == nullptr) {
            target = create_buffer(w, h);
        }
        if (target == nullptr) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        const mv_irect full{0, 0, w, h};
        const mv_irect copy = intersect(target->stale_all ? full : unite(target->stale, damage), full);
        const auto *src = static_cast<const uint8_t *>(image.pixel_data);
        auto *dst = static_cast<uint8_t *>(target->data);
        for (int32_t y = copy.y; y < copy.y + copy.height; ++y) {
            const size_t offset = static_cast<size_t>(y) * static_cast<size_t>(target->stride) +
                                  static_cast<size_t>(copy.x) * 4U;
            std::memcpy(dst + offset,
                        src + static_cast<size_t>(y) * static_cast<size_t>(image.stride) +
                            static_cast<size_t>(copy.x) * 4U,
                        static_cast<size_t>(copy.width) * 4U);
        }
        target->stale_all = false;
        target->stale = mv_irect{0, 0, 0, 0};
        for (auto &b : buffers_) {
            if (b.get() != target) {
                b->stale = unite(b->stale, damage);
            }
        }
        wl_surface_attach(surface_, target->buffer, 0, 0);
        wl_surface_damage_buffer(surface_, damage.x, damage.y, damage.width, damage.height);
        wl_surface_commit(surface_);
        target->busy = true;
        wl_display_flush(display_);
        return MV_OK;
    }

  private:
    struct Buffer {
        wl_buffer *buffer = nullptr;
        void *data = nullptr;
        size_t size = 0;
        int width = 0;
        int height = 0;
        int stride = 0;
        bool busy = false;
        bool stale_all = true;
        mv_irect stale{0, 0, 0, 0};
        Buffer() = default;
        Buffer(const Buffer &) = delete;
        Buffer &operator=(const Buffer &) = delete;
        ~Buffer() {
            if (buffer != nullptr) {
                wl_buffer_destroy(buffer);
            }
            if (data != nullptr) {
                munmap(data, size);
            }
        }
    };

    Buffer *acquire(int w, int h) {
        for (auto &b : buffers_) {
            if (!b->busy && b->width == w && b->height == h) {
                return b.get();
            }
        }
        if (buffers_.size() < 2) {
            return create_buffer(w, h);
        }
        return nullptr;
    }

    Buffer *create_buffer(int w, int h) {
        if (buffers_.size() >= 4) {
            return nullptr;
        }
        auto b = std::make_unique<Buffer>();
        b->width = w;
        b->height = h;
        b->stride = w * 4;
        b->size = static_cast<size_t>(b->stride) * static_cast<size_t>(h);
        const int fd = memfd_create("miyov-shm", MFD_CLOEXEC);
        if (fd < 0) {
            return nullptr;
        }
        if (ftruncate(fd, static_cast<off_t>(b->size)) != 0) {
            close(fd);
            return nullptr;
        }
        void *data = mmap(nullptr, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (data == MAP_FAILED) {
            close(fd);
            return nullptr;
        }
        b->data = data;
        wl_shm_pool *pool = wl_shm_create_pool(shm_, fd, static_cast<int32_t>(b->size));
        b->buffer = wl_shm_pool_create_buffer(pool, 0, w, h, b->stride,
                                              transparent_ ? WL_SHM_FORMAT_ARGB8888
                                                           : WL_SHM_FORMAT_XRGB8888);
        wl_shm_pool_destroy(pool);
        close(fd);
        static const wl_buffer_listener listener = {
            .release = [](void *data_ptr, wl_buffer *) { static_cast<Buffer *>(data_ptr)->busy = false; },
        };
        wl_buffer_add_listener(b->buffer, &listener, b.get());
        buffers_.push_back(std::move(b));
        return buffers_.back().get();
    }

    wl_display *display_;
    wl_surface *surface_;
    bool transparent_;
    wl_event_queue *queue_ = nullptr;
    wl_registry *registry_ = nullptr;
    wl_shm *shm_ = nullptr;
    std::vector<std::unique_ptr<Buffer>> buffers_;
};
#endif

#if defined(_WIN32)
class GdiPresenter final : public Presenter {
  public:
    explicit GdiPresenter(HWND hwnd) : hwnd_(hwnd) {}
    const char *name() const override { return "software (blend2d, gdi)"; }
    mv_result present(const BLImageData &image, const mv_irect &d) override {
        HDC dc = GetDC(hwnd_);
        if (dc == nullptr) {
            return MV_ERROR_PLATFORM;
        }
        IntersectClipRect(dc, d.x, d.y, d.x + d.width, d.y + d.height);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = image.size.w;
        info.bmiHeader.biHeight = -image.size.h; // top-down
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        StretchDIBits(dc, 0, 0, image.size.w, image.size.h, 0, 0, image.size.w, image.size.h,
                      image.pixel_data, &info, DIB_RGB_COLORS, SRCCOPY);
        ReleaseDC(hwnd_, dc);
        return MV_OK;
    }

  private:
    HWND hwnd_;
};
#endif

// ---- backend ----------------------------------------------------------------

class SoftwareBackend final : public Backend {
  public:
    explicit SoftwareBackend(const mv_surface_desc &s) : surface_(s) {}

    ~SoftwareBackend() override {
        if (active_) {
            ctx_.end();
        }
    }

    mv_result init() {
        switch (surface_.kind) {
        case MV_SURFACE_HEADLESS:
            break;
#if defined(MIYOV_HAVE_X11)
        case MV_SURFACE_X11: {
            auto p = std::make_unique<X11Presenter>(
                static_cast<Display *>(surface_.native_display),
                static_cast<Window>(reinterpret_cast<uintptr_t>(surface_.native_window)));
            if (const mv_result r = p->init(); r != MV_OK) {
                return r;
            }
            presenter_ = std::move(p);
            break;
        }
#endif
#if defined(MIYOV_HAVE_WAYLAND)
        case MV_SURFACE_WAYLAND: {
            auto p = std::make_unique<WaylandPresenter>(
                static_cast<wl_display *>(surface_.native_display),
                static_cast<wl_surface *>(surface_.native_window),
                (surface_.flags & MV_SURFACE_FLAG_TRANSPARENT) != 0U);
            if (const mv_result r = p->init(); r != MV_OK) {
                return r;
            }
            presenter_ = std::move(p);
            break;
        }
#endif
#if defined(_WIN32)
        case MV_SURFACE_WIN32:
            presenter_ = std::make_unique<GdiPresenter>(static_cast<HWND>(surface_.native_window));
            break;
#endif
        default:
            return MV_ERROR_UNSUPPORTED;
        }
        return allocate();
    }

    uint32_t kind() const override { return MV_RENDER_BACKEND_SOFTWARE; }
    bool transparent() const override {
        return presenter_ ? presenter_->transparent()
                          : (surface_.flags & MV_SURFACE_FLAG_TRANSPARENT) != 0U;
    }
    const char *description() const override {
        return presenter_ ? presenter_->name() : "software (blend2d, headless)";
    }

    mv_result resize(const mv_surface_desc &s) override {
        surface_.pixel_width = s.pixel_width;
        surface_.pixel_height = s.pixel_height;
        surface_.dpi_scale = s.dpi_scale;
        if (presenter_) {
            presenter_->resized();
        }
        return allocate();
    }

    mv_result begin_frame(const mv_irect &) override {
        BLContextCreateInfo info{};
        info.thread_count = 0; // synchronous: lowest latency, no worker threads
        if (ctx_.begin(image_, info) != BL_SUCCESS) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        active_ = true;
        // A new context starts unclipped.
        clip_ = mv_irect{0, 0, surface_.pixel_width, surface_.pixel_height};
        ctx_.set_comp_op(BL_COMP_OP_SRC_OVER);
        return MV_OK;
    }

    mv_result end_frame(const mv_irect &damage) override {
        ctx_.end();
        active_ = false;
        if (!presenter_ || damage.width <= 0 || damage.height <= 0) {
            return MV_OK;
        }
        BLImageData data{};
        if (image_.get_data(&data) != BL_SUCCESS) {
            return MV_ERROR_UNKNOWN;
        }
        return presenter_->present(data, damage);
    }

    void set_clip(const mv_irect &c) override {
        clip_ = c;
        ctx_.restore_clipping();
        ctx_.clip_to_rect(BLRectI(c.x, c.y, c.width, c.height));
    }

    mv_result clear(const mv_color &color) override {
        // An opaque clear of the damage is a plain store of whole pixels (the
        // clip snaps to whole pixels), done here instead of Blend2D's generic
        // copy loop.
        if (color.a >= 1.0f && clear_opaque(to_bl(color))) {
            return MV_OK;
        }
        ctx_.set_comp_op(BL_COMP_OP_SRC_COPY);
        ctx_.fill_all(to_bl(color));
        ctx_.set_comp_op(BL_COMP_OP_SRC_OVER);
        return MV_OK;
    }

    mv_result fill_rounded_rect(const mv_rect &r, const mv_corner_radii &radii,
                                const mv_color &color) override {
        const double s = surface_.dpi_scale;
        const double x0 = r.x * s;
        const double y0 = r.y * s;
        const double x1 = (r.x + r.width) * s;
        const double y1 = (r.y + r.height) * s;
        const double tl = radii.top_left * s;
        const double tr = radii.top_right * s;
        const double br = radii.bottom_right * s;
        const double bl = radii.bottom_left * s;
        const BLRgba c = to_bl(color);
        if (tl <= 0.0 && tr <= 0.0 && br <= 0.0 && bl <= 0.0) {
            if (!fill_translucent_rect(x0, y0, x1, y1, c)) {
                ctx_.fill_rect(BLRect(x0, y0, x1 - x0, y1 - y0), c);
            }
            return MV_OK;
        }
        if (tl == tr && tr == br && br == bl) {
            // The rows between the corners (whole device rows) are a plain
            // rectangle: fill them with the fast box fill and leave only the
            // two corner caps to the analytic rasterizer, whose span compositor
            // (no JIT) costs several times more per pixel. A card or panel
            // background at 1.5x was a quarter of a frame. The caps end on an
            // integer row, which adds no partial coverage, so the result is
            // the same as one rounded rect.
            const double ys = std::ceil(y0 + tl);
            const double ye = std::floor(y1 - tl);
            if (ye - ys >= 8.0 && x1 - x0 > 2.0 * tl) {
                if (!fill_translucent_rect(x0, ys, x1, ye, c)) {
                    ctx_.fill_rect(BLRect(x0, ys, x1 - x0, ye - ys), c);
                }
                BLPath caps;
                caps.move_to(x0, ys);
                caps.line_to(x0, y0 + tl);
                caps.arc_to(x0 + tl, y0 + tl, tl, tl, kPi, kPi / 2.0);
                caps.line_to(x1 - tl, y0);
                caps.arc_to(x1 - tl, y0 + tl, tl, tl, -kPi / 2.0, kPi / 2.0);
                caps.line_to(x1, ys);
                caps.close();
                caps.move_to(x1, ye);
                caps.line_to(x1, y1 - tl);
                caps.arc_to(x1 - tl, y1 - tl, tl, tl, 0.0, kPi / 2.0);
                caps.line_to(x0 + tl, y1);
                caps.arc_to(x0 + tl, y1 - tl, tl, tl, kPi / 2.0, kPi / 2.0);
                caps.line_to(x0, ye);
                caps.close();
                ctx_.fill_path(caps, c);
                return MV_OK;
            }
            ctx_.fill_round_rect(BLRoundRect(x0, y0, x1 - x0, y1 - y0, tl, tl), c);
            return MV_OK;
        }
        BLPath path;
        path.move_to(x0 + tl, y0);
        path.line_to(x1 - tr, y0);
        if (tr > 0.0) {
            path.arc_to(x1 - tr, y0 + tr, tr, tr, -kPi / 2.0, kPi / 2.0);
        }
        path.line_to(x1, y1 - br);
        if (br > 0.0) {
            path.arc_to(x1 - br, y1 - br, br, br, 0.0, kPi / 2.0);
        }
        path.line_to(x0 + bl, y1);
        if (bl > 0.0) {
            path.arc_to(x0 + bl, y1 - bl, bl, bl, kPi / 2.0, kPi / 2.0);
        }
        path.line_to(x0, y0 + tl);
        if (tl > 0.0) {
            path.arc_to(x0 + tl, y0 + tl, tl, tl, kPi, kPi / 2.0);
        }
        path.close();
        ctx_.fill_path(path, c);
        return MV_OK;
    }

    mv_result fill_linear_gradient(const mv_rect &r, mv_point start, mv_point end,
                                   const StopList &stops) override {
        const double s = surface_.dpi_scale;
        BLGradient gradient(BLLinearGradientValues(start.x * s, start.y * s, end.x * s, end.y * s));
        for (const mv_gradient_stop &stop : stops) {
            gradient.add_stop(stop.offset, to_bl64(stop.color));
        }
        ctx_.fill_rect(BLRect(r.x * s, r.y * s, r.width * s, r.height * s), gradient);
        return MV_OK;
    }

    mv_result draw_shadow(const mv_rect &r, const mv_corner_radii &radii, float sigma, mv_point offset,
                          const mv_color &color) override {
        const float s = surface_.dpi_scale;
        const float sig = sigma * s;
        const mv_rect shape{(r.x + offset.x), (r.y + offset.y), r.width, r.height};
        if (sig < 0.5f) {
            return fill_rounded_rect(shape, radii, color);
        }
        const float x0 = shape.x * s;
        const float y0 = shape.y * s;
        const float hw = shape.width * s * 0.5f;
        const float hh = shape.height * s * 0.5f;
        const float reach = 3.0f * sig;
        const mv_irect bounds{static_cast<int32_t>(std::floor(x0 - reach)),
                              static_cast<int32_t>(std::floor(y0 - reach)),
                              static_cast<int32_t>(std::ceil(2.0f * (hw + reach))) + 1,
                              static_cast<int32_t>(std::ceil(2.0f * (hh + reach))) + 1};
        const mv_irect area = intersect(bounds, clip_);
        if (area.width <= 0 || area.height <= 0) {
            return MV_OK;
        }
        ShadowKey key{};
        key.width = bounds.width;
        key.height = bounds.height;
        key.cx = x0 + hw - static_cast<float>(bounds.x); // centre, relative to the bounds
        key.cy = y0 + hh - static_cast<float>(bounds.y);
        key.hw = hw;
        key.hh = hh;
        key.sigma = sig;
        key.radii[0] = radii.top_left * s;
        key.radii[1] = radii.top_right * s;
        key.radii[2] = radii.bottom_right * s;
        key.radii[3] = radii.bottom_left * s;
        const BLRgba c = to_bl(color);
        try {
            const ShadowMask *mask = find_shadow(key);
            if (mask == nullptr) {
                ShadowMask built = build_shadow(key);
                if (built.bytes > kShadowCacheBytes / 2) {
                    // Too large to keep (a window-sized shadow): draw it once.
                    draw_shadow_mask(built, bounds, area, c);
                    return MV_OK;
                }
                mask = &keep_shadow(std::move(built));
            }
            draw_shadow_mask(*mask, bounds, area, c);
        } catch (const std::bad_alloc &) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        return MV_OK;
    }

    mv_result draw_image_quads(const mv_image_view &image, const mv_image_quad *quads, size_t count,
                               const mv_color &color) override {
        if (image.format == MV_PIXEL_LCD_RGBA && !transparent()) {
            return draw_lcd(image, quads, count, color);
        }
        BLImage source;
        if (image.format == MV_PIXEL_A8) {
            // Wrap the caller's pixels: Blend2D renders synchronously here
            // (thread_count 0), so they are read before this call returns.
            if (source.create_from_data(image.width, image.height, BL_FORMAT_A8,
                                        const_cast<uint8_t *>(image.pixels), image.stride,
                                        BL_DATA_ACCESS_READ, nullptr, nullptr) != BL_SUCCESS) {
                return MV_ERROR_OUT_OF_MEMORY;
            }
            const BLRgba c = to_bl(color);
            for (size_t i = 0; i < count; ++i) {
                const mv_image_quad &q = quads[i];
                ctx_.fill_mask(BLPointI(q.dst_x, q.dst_y), source,
                               BLRectI(q.src_x, q.src_y, q.width, q.height), c);
            }
            return MV_OK;
        }
        // LCD on a translucent target (drawn as grayscale from the max
        // channel) and premultiplied RGBA: convert each block to PRGB32.
        const bool lcd = image.format == MV_PIXEL_LCD_RGBA;
        const BLRgba32 solid(static_cast<uint32_t>(std::lround(color.r * 255.0f)),
                             static_cast<uint32_t>(std::lround(color.g * 255.0f)),
                             static_cast<uint32_t>(std::lround(color.b * 255.0f)), 255U);
        ctx_.save();
        ctx_.set_global_alpha(color.a);
        for (size_t i = 0; i < count; ++i) {
            const mv_image_quad &q = quads[i];
            if (q.width <= 0 || q.height <= 0) {
                continue;
            }
            if (lcd) {
                BLImage mask;
                BLImageData md{};
                if (mask.create(q.width, q.height, BL_FORMAT_A8) != BL_SUCCESS ||
                    mask.make_mutable(&md) != BL_SUCCESS) {
                    ctx_.restore();
                    return MV_ERROR_OUT_OF_MEMORY;
                }
                for (int32_t y = 0; y < q.height; ++y) {
                    const uint8_t *src = image.pixels + static_cast<intptr_t>(q.src_y + y) * image.stride +
                                         static_cast<intptr_t>(q.src_x) * 4;
                    auto *dst = static_cast<uint8_t *>(md.pixel_data) + static_cast<intptr_t>(y) * md.stride;
                    for (int32_t x = 0; x < q.width; ++x) {
                        dst[x] = src[x * 4 + 3];
                    }
                }
                ctx_.fill_mask(BLPointI(q.dst_x, q.dst_y), mask, solid);
                continue;
            }
            BLImage block;
            BLImageData bd{};
            if (block.create(q.width, q.height, BL_FORMAT_PRGB32) != BL_SUCCESS ||
                block.make_mutable(&bd) != BL_SUCCESS) {
                ctx_.restore();
                return MV_ERROR_OUT_OF_MEMORY;
            }
            for (int32_t y = 0; y < q.height; ++y) {
                const uint8_t *src = image.pixels + static_cast<intptr_t>(q.src_y + y) * image.stride +
                                     static_cast<intptr_t>(q.src_x) * 4;
                auto *dst = static_cast<uint8_t *>(bd.pixel_data) + static_cast<intptr_t>(y) * bd.stride;
                for (int32_t x = 0; x < q.width; ++x) { // RGBA -> BGRA (PRGB32 little endian)
                    dst[x * 4 + 0] = src[x * 4 + 2];
                    dst[x * 4 + 1] = src[x * 4 + 1];
                    dst[x * 4 + 2] = src[x * 4 + 0];
                    dst[x * 4 + 3] = src[x * 4 + 3];
                }
            }
            ctx_.blit_image(BLPointI(q.dst_x, q.dst_y), block);
        }
        ctx_.restore();
        return MV_OK;
    }

    void trim() override {
        shadows_.clear();
        shadows_.shrink_to_fit();
        shadow_bytes_ = 0;
    }

    mv_result read_pixels(const uint8_t **out_rgba, int32_t *out_width, int32_t *out_height) override {
        if (active_) {
            ctx_.flush(BL_CONTEXT_FLUSH_SYNC);
        }
        BLImageData data{};
        if (image_.get_data(&data) != BL_SUCCESS) {
            return MV_ERROR_UNKNOWN;
        }
        const int w = data.size.w;
        const int h = data.size.h;
        try {
            rgba_.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4U);
        } catch (const std::bad_alloc &) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        // Premultiplied BGRA32 -> straight RGBA8.
        for (int y = 0; y < h; ++y) {
            const auto *src = static_cast<const uint8_t *>(data.pixel_data) +
                              static_cast<intptr_t>(y) * data.stride;
            uint8_t *dst = rgba_.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4U;
            for (int x = 0; x < w; ++x) {
                const uint8_t b = src[x * 4 + 0];
                const uint8_t g = src[x * 4 + 1];
                const uint8_t r = src[x * 4 + 2];
                const uint8_t a = src[x * 4 + 3];
                auto unpremultiply = [a](uint8_t v) {
                    return a == 0 ? uint8_t{0}
                                  : static_cast<uint8_t>(std::min(255, (v * 255 + a / 2) / a));
                };
                dst[x * 4 + 0] = unpremultiply(r);
                dst[x * 4 + 1] = unpremultiply(g);
                dst[x * 4 + 2] = unpremultiply(b);
                dst[x * 4 + 3] = a;
            }
        }
        *out_rgba = rgba_.data();
        if (out_width != nullptr) {
            *out_width = w;
        }
        if (out_height != nullptr) {
            *out_height = h;
        }
        return MV_OK;
    }

  private:
    // Translucent axis-aligned rectangles (modal dims, hover and selection
    // tints) are the costliest common fill, and opaque ones (backgrounds,
    // panels, the middle of rounded rects) the most frequent: this build of Blend2D has no JIT,
    // so its generic SrcOver loop runs ~2 ns per pixel. Blend the whole-pixel
    // interior here with the same arithmetic Blend2D uses (premultiplied
    // source, Dca' = Sca + div255(Dca * (255 - Sa))), so the pixels match
    // exactly, and leave the fractional edge strips to Blend2D. Returns false
    // when the fill is not one this path handles. Only with SSE2: a plain C++
    // loop is no faster than Blend2D's.
    bool fill_translucent_rect(double x0, double y0, double x1, double y1, const BLRgba &c) {
#if !defined(MV_SOFTWARE_SSE2)
        (void)x0, (void)y0, (void)x1, (void)y1, (void)c;
        return false;
#else
        if (!active_ || !(c.a > 0.0f && c.a <= 1.0f) || ctx_.comp_op() != BL_COMP_OP_SRC_OVER ||
            ctx_.global_alpha() != 1.0 || ctx_.fill_alpha() != 1.0 ||
            ctx_.final_transform().type() != BL_TRANSFORM_TYPE_IDENTITY) {
            return false;
        }
        if (!(x1 > x0 && y1 > y0) || !std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) ||
            !std::isfinite(y1)) {
            return false;
        }
        constexpr double kMaxCoord = 1 << 24;
        if (std::fabs(x0) > kMaxCoord || std::fabs(y0) > kMaxCoord || std::fabs(x1) > kMaxCoord ||
            std::fabs(y1) > kMaxCoord) {
            return false;
        }
        // The whole pixels inside the rect, then inside the clip.
        const int ix0 = static_cast<int>(std::ceil(x0));
        const int iy0 = static_cast<int>(std::ceil(y0));
        const int ix1 = static_cast<int>(std::floor(x1));
        const int iy1 = static_cast<int>(std::floor(y1));
        const mv_irect bounds{0, 0, surface_.pixel_width, surface_.pixel_height};
        const mv_irect whole{ix0, iy0, std::max(0, ix1 - ix0), std::max(0, iy1 - iy0)};
        const mv_irect inner = intersect(intersect(whole, clip_), bounds);
        constexpr int64_t kMinPixels = 1024; // below this Blend2D's setup cost dominates
        if (inner.width <= 0 || inner.height <= 0 ||
            static_cast<int64_t>(inner.width) * inner.height < kMinPixels) {
            return false;
        }
        // Premultiply exactly as Blend2D does for a color passed to a fill
        // call: round to 8-bit straight RGBA, then multiply by alpha.
        const auto to_u8 = [](float v) {
            return static_cast<uint32_t>(static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f));
        };
        const uint32_t sa = to_u8(c.a);
        if (sa == 0U) {
            return false;
        }
        const auto premul = [sa](uint32_t v) { return ((v * sa + 0x80U) * 0x101U) >> 16; };
        const uint32_t src =
            (sa << 24) | (premul(to_u8(c.r)) << 16) | (premul(to_u8(c.g)) << 8) | premul(to_u8(c.b));
        ctx_.flush(BL_CONTEXT_FLUSH_SYNC);
        BLImageData fb{};
        if (image_.get_data(&fb) != BL_SUCCESS) {
            return false;
        }
        if (sa >= 255U) {
            copy_span_rows(fb, inner, src); // opaque: SrcOver is a plain store
        } else {
            blend_span_rows(fb, inner, src, 255U - sa);
        }
        // Fractional edges: top and bottom strips span the full width, the
        // side strips only the interior rows, so no pixel is blended twice.
        const double ry0 = static_cast<double>(iy0);
        const double ry1 = static_cast<double>(iy1);
        if (ry0 > y0) {
            ctx_.fill_rect(BLRect(x0, y0, x1 - x0, std::min(ry0, y1) - y0), c);
        }
        if (y1 > ry1 && ry1 >= ry0) {
            ctx_.fill_rect(BLRect(x0, ry1, x1 - x0, y1 - ry1), c);
        }
        if (static_cast<double>(ix0) > x0) {
            ctx_.fill_rect(BLRect(x0, ry0, std::min(static_cast<double>(ix0), x1) - x0, ry1 - ry0), c);
        }
        if (x1 > static_cast<double>(ix1) && ix1 >= ix0) {
            ctx_.fill_rect(BLRect(static_cast<double>(ix1), ry0, x1 - ix1, ry1 - ry0), c);
        }
        // Parts of the interior the clip or the image cut off were not
        // blended above and are outside Blend2D's clip, so nothing else to do.
        return true;
#endif
    }

    bool clear_opaque(const BLRgba &c) {
#if !defined(MV_SOFTWARE_SSE2)
        (void)c;
        return false;
#else
        if (!active_ || ctx_.global_alpha() != 1.0 || ctx_.final_transform().type() != BL_TRANSFORM_TYPE_IDENTITY) {
            return false;
        }
        const mv_irect area = intersect(clip_, mv_irect{0, 0, surface_.pixel_width, surface_.pixel_height});
        if (area.width <= 0 || area.height <= 0) {
            return true;
        }
        const auto to_u8 = [](float v) {
            return static_cast<uint32_t>(static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f));
        };
        const uint32_t src = 0xFF000000U | (to_u8(c.r) << 16) | (to_u8(c.g) << 8) | to_u8(c.b);
        ctx_.flush(BL_CONTEXT_FLUSH_SYNC);
        BLImageData fb{};
        if (image_.get_data(&fb) != BL_SUCCESS) {
            return false;
        }
        copy_span_rows(fb, area, src);
        return true;
#endif
    }

    static void copy_span_rows(const BLImageData &fb, const mv_irect &area, uint32_t src) {
        for (int32_t y = area.y; y < area.y + area.height; ++y) {
            auto *row = reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(fb.pixel_data) +
                                                     static_cast<intptr_t>(y) * fb.stride) +
                        area.x;
            std::fill(row, row + area.width, src);
        }
    }

    static void blend_span_rows(const BLImageData &fb, const mv_irect &area, uint32_t src, uint32_t inv_a) {
        for (int32_t y = area.y; y < area.y + area.height; ++y) {
            auto *row = reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(fb.pixel_data) +
                                                     static_cast<intptr_t>(y) * fb.stride) +
                        area.x;
            int32_t x = 0;
#if defined(MV_SOFTWARE_SSE2)
            const __m128i s4 = _mm_set1_epi32(static_cast<int>(src));
            const __m128i inv = _mm_set1_epi16(static_cast<short>(inv_a));
            const __m128i half = _mm_set1_epi16(0x80);
            const __m128i k101 = _mm_set1_epi16(0x0101);
            const __m128i zero = _mm_setzero_si128();
            for (; x + 4 <= area.width; x += 4) {
                const __m128i d = _mm_loadu_si128(reinterpret_cast<const __m128i *>(row + x));
                __m128i lo = _mm_mullo_epi16(_mm_unpacklo_epi8(d, zero), inv);
                __m128i hi = _mm_mullo_epi16(_mm_unpackhi_epi8(d, zero), inv);
                lo = _mm_mulhi_epu16(_mm_add_epi16(lo, half), k101);
                hi = _mm_mulhi_epu16(_mm_add_epi16(hi, half), k101);
                _mm_storeu_si128(reinterpret_cast<__m128i *>(row + x),
                                 _mm_add_epi8(_mm_packus_epi16(lo, hi), s4));
            }
#endif
            for (; x < area.width; ++x) {
                const uint32_t d = row[x];
                uint32_t out = 0;
                for (int shift = 0; shift < 32; shift += 8) {
                    const uint32_t v = ((((d >> shift) & 0xFFU) * inv_a + 0x80U) * 0x101U) >> 16;
                    out |= ((v + ((src >> shift) & 0xFFU)) & 0xFFU) << shift;
                }
                row[x] = out;
            }
        }
    }

    // Subpixel text on an opaque target: per-channel coverage blended
    // straight into the framebuffer (Blend2D has no per-channel masks).
    mv_result draw_lcd(const mv_image_view &image, const mv_image_quad *quads, size_t count,
                       const mv_color &color) {
        if (active_) {
            ctx_.flush(BL_CONTEXT_FLUSH_SYNC);
        }
        BLImageData fb{};
        if (image_.get_data(&fb) != BL_SUCCESS) {
            return MV_ERROR_UNKNOWN;
        }
        const mv_irect bounds{0, 0, fb.size.w, fb.size.h};
        const mv_irect clip = intersect(clip_, bounds);
        // Color channels in framebuffer order (B, G, R) and the coverage
        // channel feeding each.
        const float col[3] = {color.b, color.g, color.r};
        const int cov_index[3] = {2, 1, 0};
        for (size_t i = 0; i < count; ++i) {
            const mv_image_quad &q = quads[i];
            const mv_irect area = intersect(mv_irect{q.dst_x, q.dst_y, q.width, q.height}, clip);
            for (int32_t y = area.y; y < area.y + area.height; ++y) {
                const uint8_t *src = image.pixels +
                                     static_cast<intptr_t>(q.src_y + (y - q.dst_y)) * image.stride +
                                     static_cast<intptr_t>(q.src_x + (area.x - q.dst_x)) * 4;
                auto *dst = static_cast<uint8_t *>(fb.pixel_data) + static_cast<intptr_t>(y) * fb.stride +
                            static_cast<intptr_t>(area.x) * 4;
                for (int32_t x = 0; x < area.width; ++x, src += 4, dst += 4) {
                    if (src[3] == 0) {
                        continue;
                    }
                    for (int ch = 0; ch < 3; ++ch) {
                        const float a = color.a * static_cast<float>(src[cov_index[ch]]) * (1.0f / 255.0f);
                        const float v = col[ch] * a * 255.0f + static_cast<float>(dst[ch]) * (1.0f - a);
                        dst[ch] = static_cast<uint8_t>(std::clamp(std::lround(v), 0L, 255L));
                    }
                    const float a = color.a * static_cast<float>(src[3]) * (1.0f / 255.0f);
                    const float v = 255.0f * a + static_cast<float>(dst[3]) * (1.0f - a);
                    dst[3] = static_cast<uint8_t>(std::clamp(std::lround(v), 0L, 255L));
                }
            }
        }
        return MV_OK;
    }

    mv_result allocate() {
        BLImage image;
        if (image.create(surface_.pixel_width, surface_.pixel_height, BL_FORMAT_PRGB32) != BL_SUCCESS) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        // Start transparent black so the first partial frame is defined.
        BLImageData data{};
        if (image.make_mutable(&data) != BL_SUCCESS) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        for (int y = 0; y < data.size.h; ++y) {
            std::memset(static_cast<uint8_t *>(data.pixel_data) + static_cast<intptr_t>(y) * data.stride,
                        0, static_cast<size_t>(data.size.w) * 4U);
        }
        image_ = std::move(image);
        return MV_OK;
    }

    // ---- shadow masks ---------------------------------------------------------------
    //
    // A shadow's coverage depends only on its size, corner radii, blur and
    // sub-pixel position, so the masks of the last few shadows are kept: a
    // card or popup repainted every frame (an animation, typing) then costs
    // one masked composite instead of a per-pixel Gaussian integral. The
    // fully covered middle is never stored (a plain fill), only the four
    // bands around it. The cache holds at most kShadowCacheBytes and is
    // dropped by trim() when the app goes idle.

    struct ShadowKey {
        int32_t width;
        int32_t height;
        float cx;
        float cy;
        float hw;
        float hh;
        float sigma;
        float radii[4];
        bool operator==(const ShadowKey &o) const {
            return width == o.width && height == o.height && cx == o.cx && cy == o.cy && hw == o.hw &&
                   hh == o.hh && sigma == o.sigma && radii[0] == o.radii[0] && radii[1] == o.radii[1] &&
                   radii[2] == o.radii[2] && radii[3] == o.radii[3];
        }
    };

    struct ShadowBand {
        mv_irect rect{0, 0, 0, 0}; // relative to the shadow's bounds
        std::vector<uint8_t> pixels;
    };

    struct ShadowMask {
        ShadowKey key{};
        mv_irect solid{0, 0, 0, 0}; // fully covered, relative to the bounds
        ShadowBand bands[4];
        size_t bytes = 0;
        uint64_t used = 0;
    };

    static constexpr size_t kShadowCacheBytes = 2U * 1024U * 1024U;
    static constexpr size_t kShadowCacheEntries = 8;

    const ShadowMask *find_shadow(const ShadowKey &key) {
        for (ShadowMask &m : shadows_) {
            if (m.key == key) {
                m.used = ++shadow_clock_;
                return &m;
            }
        }
        return nullptr;
    }

    const ShadowMask &keep_shadow(ShadowMask &&mask) {
        mask.used = ++shadow_clock_;
        shadow_bytes_ += mask.bytes;
        shadows_.push_back(std::move(mask));
        while (shadows_.size() > 1U && (shadows_.size() > kShadowCacheEntries || shadow_bytes_ > kShadowCacheBytes)) {
            auto oldest = std::min_element(shadows_.begin(), shadows_.end() - 1,
                                           [](const ShadowMask &a, const ShadowMask &b) { return a.used < b.used; });
            shadow_bytes_ -= oldest->bytes;
            shadows_.erase(oldest);
        }
        return shadows_.back();
    }

    static ShadowMask build_shadow(const ShadowKey &k) {
        ShadowMask m;
        m.key = k;
        const float sig = k.sigma;
        const float reach = 3.0f * sig;
        const float max_r = std::max(std::max(k.radii[0], k.radii[1]), std::max(k.radii[2], k.radii[3]));
        // Points this far inside the rect are fully covered.
        const float inner_x = k.hw - max_r - reach;
        const float inner_y = k.hh - max_r - reach;
        // Where the blur kernel (3 sigma) cannot reach a rounded corner the
        // shadow is that of a sharp rectangle: the product of two 1-D erf
        // profiles, computed once per column and once per row. Only the four
        // corner zones take the per-pixel integral.
        const float straight_x = inner_x;
        const float straight_y = inner_y;
        const mv_irect all{0, 0, k.width, k.height};
        if (inner_x > 0.0f && inner_y > 0.0f) {
            // Every pixel whose centre is inside this rect has coverage 1.
            const auto sx0 = static_cast<int32_t>(std::ceil(k.cx - inner_x));
            const auto sy0 = static_cast<int32_t>(std::ceil(k.cy - inner_y));
            const auto sx1 = static_cast<int32_t>(std::floor(k.cx + inner_x));
            const auto sy1 = static_cast<int32_t>(std::floor(k.cy + inner_y));
            m.solid = intersect(mv_irect{sx0, sy0, sx1 - sx0, sy1 - sy0}, all);
        }
        mv_irect rects[4] = {};
        if (m.solid.width > 0 && m.solid.height > 0) {
            const int32_t sx1 = m.solid.x + m.solid.width;
            const int32_t sy1 = m.solid.y + m.solid.height;
            rects[0] = mv_irect{0, 0, k.width, m.solid.y};                          // top
            rects[1] = mv_irect{0, sy1, k.width, k.height - sy1};                   // bottom
            rects[2] = mv_irect{0, m.solid.y, m.solid.x, m.solid.height};           // left
            rects[3] = mv_irect{sx1, m.solid.y, k.width - sx1, m.solid.height};     // right
        } else {
            m.solid = mv_irect{0, 0, 0, 0};
            rects[0] = all;
        }
        std::vector<float> col;
        for (int i = 0; i < 4; ++i) {
            const mv_irect b = rects[i];
            ShadowBand &band = m.bands[i];
            band.rect = b;
            if (b.width <= 0 || b.height <= 0) {
                band.rect = mv_irect{0, 0, 0, 0};
                continue;
            }
            col.resize(static_cast<size_t>(b.width));
            for (int32_t x = 0; x < b.width; ++x) {
                const float px = static_cast<float>(b.x + x) + 0.5f - k.cx;
                col[static_cast<size_t>(x)] = shadow::segment(px, k.hw, sig);
            }
            band.pixels.resize(static_cast<size_t>(b.width) * static_cast<size_t>(b.height));
            for (int32_t y = 0; y < b.height; ++y) {
                uint8_t *row = band.pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(b.width);
                const float py = static_cast<float>(b.y + y) + 0.5f - k.cy;
                const float row_factor = shadow::segment(py, k.hh, sig);
                const bool row_straight = std::fabs(py) < straight_y;
                for (int32_t x = 0; x < b.width; ++x) {
                    const float px = static_cast<float>(b.x + x) + 0.5f - k.cx;
                    float coverage = 1.0f;
                    if (row_straight || std::fabs(px) < straight_x) {
                        if (!(std::fabs(px) < inner_x && std::fabs(py) < inner_y)) {
                            coverage = std::clamp(col[static_cast<size_t>(x)] * row_factor, 0.0f, 1.0f);
                        }
                    } else {
                        const float corner = px < 0.0f ? (py < 0.0f ? k.radii[0] : k.radii[3])
                                                       : (py < 0.0f ? k.radii[1] : k.radii[2]);
                        coverage =
                            std::clamp(shadow::rounded_box_shadow(px, py, k.hw, k.hh, corner, sig), 0.0f, 1.0f);
                    }
                    // coverage is in 0..1: + 0.5 and truncation round it.
                    row[x] = static_cast<uint8_t>(coverage * 255.0f + 0.5f);
                }
            }
            m.bytes += band.pixels.size();
        }
        return m;
    }

    void draw_shadow_mask(const ShadowMask &m, const mv_irect &bounds, const mv_irect &area, const BLRgba &c) {
        for (const ShadowBand &band : m.bands) {
            if (band.rect.width <= 0 || band.rect.height <= 0) {
                continue;
            }
            const mv_irect at{bounds.x + band.rect.x, bounds.y + band.rect.y, band.rect.width, band.rect.height};
            const mv_irect part = intersect(at, area);
            if (part.width <= 0 || part.height <= 0) {
                continue;
            }
            BLImage mask;
            if (mask.create_from_data(band.rect.width, band.rect.height, BL_FORMAT_A8,
                                      const_cast<uint8_t *>(band.pixels.data()), band.rect.width,
                                      BL_DATA_ACCESS_READ, nullptr, nullptr) != BL_SUCCESS) {
                continue;
            }
            // Synchronous rendering (thread_count 0): read before this returns.
            ctx_.fill_mask(BLPointI(part.x, part.y), mask,
                           BLRectI(part.x - at.x, part.y - at.y, part.width, part.height), c);
        }
        if (m.solid.width > 0 && m.solid.height > 0) {
            const mv_irect solid = intersect(
                mv_irect{bounds.x + m.solid.x, bounds.y + m.solid.y, m.solid.width, m.solid.height}, area);
            if (solid.width > 0 && solid.height > 0 &&
                !fill_translucent_rect(solid.x, solid.y, solid.x + solid.width, solid.y + solid.height, c)) {
                ctx_.fill_rect(BLRectI(solid.x, solid.y, solid.width, solid.height), c);
            }
        }
    }

    mv_surface_desc surface_;
    BLImage image_;
    BLContext ctx_;
    bool active_ = false;
    mv_irect clip_{0, 0, 0, 0};
    std::vector<ShadowMask> shadows_;
    size_t shadow_bytes_ = 0;
    uint64_t shadow_clock_ = 0;
    std::unique_ptr<Presenter> presenter_;
    std::vector<uint8_t> rgba_;
};

} // namespace

BackendResult create_software_backend(const mv_surface_desc &surface) {
    auto backend = std::make_unique<SoftwareBackend>(surface);
    const mv_result r = backend->init();
    if (r != MV_OK) {
        return BackendResult{nullptr, r};
    }
    return BackendResult{std::move(backend), MV_OK};
}

} // namespace miyov::render
