// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-render Direct2D backend (Windows).
//
// Device: D3D11 with BGRA support, hardware first and WARP as the fallback,
// shared by a Direct2D 1.1 device context.
//
// Presentation: a DXGI flip-sequential swap chain made with
// CreateSwapChainForComposition and attached to the HWND through
// DirectComposition: premultiplied alpha for MV_SURFACE_FLAG_TRANSPARENT
// windows (the DWM backdrop shows through translucent pixels), alpha ignored
// for opaque ones. DirectComposition is what lets the backend swap devices
// without a blank frame (see "GPU release" below).
//
// Damage: all drawing goes to a persistent offscreen target that always holds
// the full last frame; the app only redraws the damage rect into it.
// end_frame() copies the whole offscreen target to the back buffer (one GPU
// copy, only on frames that change something) and calls Present1 with the
// damage as the dirty rect, so DWM recomposes only what changed and nothing
// runs while the window is idle.
//
// The whole copy matters: Present1 requires everything outside the dirty
// rect to match the previous frame, and the back buffer DXGI hands out did
// not hold the frame from two presents ago on Windows 11 or Server 2022
// (opaque and DirectComposition swap chains alike). Copying only the damage
// of the last two frames relied on that, and the window lost everything but
// the recent damage (tests/native/test_chrome_win32.cpp checks this).
//
// Coordinates: the context keeps 96 DPI (1 DIP = 1 physical pixel); the
// backend multiplies logical geometry by dpi_scale itself so clips, which
// arrive in physical pixels, line up exactly.
//
// Shadows: the shape is rasterized once into a small cached alpha bitmap on
// a second device context and blurred on the GPU by the built-in
// CLSID_D2D1Shadow effect (standard deviation = sigma in physical pixels).
// Masks are A8 (1 byte per pixel) where the driver allows it, and the cache
// is capped at kShadowCacheSize entries and kShadowCacheBytes.
//
// Memory: trim() (mv_canvas_trim, called by the app once it goes idle)
// drops the shadow cache, Direct2D's internal caches and the driver's
// staging memory (IDXGIDevice3::Trim). Without it, a maximize or a live
// resize left the private working set at 30+ MB long after the window went
// idle, against 10 MB at startup.
//
// GPU only when needed: a GPU driver can hold 20+ MB in the process for as
// long as a D3D11 device exists (Intel iGPU: ~20 MB that no device flag
// reduces). A window therefore starts on a WARP (CPU) device, which draws a
// few widgets or a typed letter just as fast, and moves to the GPU for a
// stream of frames (kStreamFrames), heavy ones (kSlowFrameMs) or a large window
// (kLargeWindow). MIYOV_GPU_START=1
// starts on the GPU, and so does MIYOV_GPU_IDLE_RELEASE_SECONDS=off.
//
// GPU release: trim() moves the window back onto a WARP device when it is
// minimized, in the background, or idle in the foreground for
// MIYOV_GPU_IDLE_RELEASE_SECONDS (default 10; "off" disables), and never
// sooner: the last frame is read back, shown through a new WARP swap chain,
// swapped in by one DirectComposition commit, and then the GPU device is
// released. When the GPU is needed, frames go on drawing on WARP (no stall)
// while a background thread creates the GPU device; the next frame switches, which blocks the window thread only for the switch itself.
// The description reports the GPU restart time and that block.
//
// Device loss (driver update, TDR, adapter removal) recreates every resource
// and invalidates the HWND so miyov-window posts a full repaint.

#include "render_impl.hpp"

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_3.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <thread>
#include <utility>
#include <vector>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <list>
#include <mutex>
#include <system_error>
#include <unordered_map>
#include <new>

namespace miyov::render {
namespace {

using Microsoft::WRL::ComPtr;

constexpr bool failed(HRESULT hr) { return hr < 0; }

using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

bool env_is(const char *name, const char *value) {
    char buffer[16] = {};
    const DWORD len = GetEnvironmentVariableA(name, buffer, sizeof(buffer));
    return len > 0 && len < sizeof(buffer) && std::strcmp(buffer, value) == 0;
}

// Seconds of foreground idle before trim() releases the GPU; < 0 = never.
double gpu_release_after_seconds() {
    char buffer[32] = {};
    const DWORD len = GetEnvironmentVariableA("MIYOV_GPU_IDLE_RELEASE_SECONDS", buffer, sizeof(buffer));
    if (len == 0 || len >= sizeof(buffer)) {
        return 10.0;
    }
    if (std::strcmp(buffer, "off") == 0) {
        return -1.0;
    }
    char *end = nullptr;
    const double v = std::strtod(buffer, &end);
    return end != buffer && v >= 0.0 ? v : 10.0;
}

// Whether windows start on the CPU device, see "GPU only when needed".
bool starts_without_gpu() { return gpu_release_after_seconds() >= 0.0 && !env_is("MIYOV_GPU_START", "1"); }

// A D3D11 device for Direct2D: hardware unless want_warp (or forced by
// MIYOV_D3D_DRIVER=warp), WARP as the fallback. Safe on any thread.
HRESULT create_d3d(bool want_warp, ComPtr<ID3D11Device> &out, bool &is_warp) {
    // No driver worker threads: an idle window gains nothing from them.
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS;
    if (env_is("MIYOV_D3D_SINGLETHREADED", "1")) {
        flags |= D3D11_CREATE_DEVICE_SINGLETHREADED;
    }
    static const D3D_FEATURE_LEVEL all_levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                                   D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0,
                                                   D3D_FEATURE_LEVEL_9_3};
    // MIYOV_D3D_LEVEL=10 or 9 caps the feature level (diagnostics).
    size_t first_level = 0;
    if (env_is("MIYOV_D3D_LEVEL", "10")) {
        first_level = 2;
    } else if (env_is("MIYOV_D3D_LEVEL", "9")) {
        first_level = 4;
    }
    const D3D_FEATURE_LEVEL *levels = all_levels + first_level;
    const UINT level_count = static_cast<UINT>(sizeof(all_levels) / sizeof(all_levels[0]) - first_level);
    out.Reset();
    HRESULT hr = E_FAIL;
    is_warp = false;
    if (!want_warp && !env_is("MIYOV_D3D_DRIVER", "warp")) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, level_count,
                               D3D11_SDK_VERSION, out.GetAddressOf(), nullptr, nullptr);
    }
    if (failed(hr)) {
        out.Reset();
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, level_count,
                               D3D11_SDK_VERSION, out.GetAddressOf(), nullptr, nullptr);
        is_warp = true;
    }
    return hr;
}

constexpr size_t kShadowCacheSize = 16;
constexpr size_t kShadowCacheBytes = size_t{4} << 20;

D2D1_COLOR_F to_d2d(const mv_color &c) { return D2D1_COLOR_F{c.r, c.g, c.b, c.a}; }

D2D1_RECT_F to_rectf(const mv_irect &r) {
    return D2D1_RECT_F{static_cast<float>(r.x), static_cast<float>(r.y),
                       static_cast<float>(r.x + r.width), static_cast<float>(r.y + r.height)};
}

mv_irect intersect(const mv_irect &a, const mv_irect &b) {
    const int32_t x0 = std::max(a.x, b.x);
    const int32_t y0 = std::max(a.y, b.y);
    const int32_t x1 = std::min(a.x + a.width, b.x + b.width);
    const int32_t y1 = std::min(a.y + a.height, b.y + b.height);
    if (x1 <= x0 || y1 <= y0) {
        return mv_irect{0, 0, 0, 0};
    }
    return mv_irect{x0, y0, x1 - x0, y1 - y0};
}

bool is_device_lost(HRESULT hr) {
    // Casts: some SDKs define these codes as unsigned constants.
    return hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET) ||
           hr == static_cast<HRESULT>(DXGI_ERROR_DEVICE_REMOVED) ||
           hr == static_cast<HRESULT>(DXGI_ERROR_DEVICE_RESET) ||
           hr == static_cast<HRESULT>(DXGI_ERROR_DEVICE_HUNG) ||
           hr == static_cast<HRESULT>(DXGI_ERROR_DRIVER_INTERNAL_ERROR);
}

// Cached rasterized shape used as the shadow effect input.
struct ShadowKey {
    int32_t width = 0;
    int32_t height = 0;
    int32_t frac_x = 0; // subpixel origin in 1/4 px
    int32_t frac_y = 0;
    std::array<int32_t, 4> radii{}; // 1/4 px
    bool operator==(const ShadowKey &o) const {
        return width == o.width && height == o.height && frac_x == o.frac_x &&
               frac_y == o.frac_y && radii == o.radii;
    }
};

struct ShadowEntry {
    ShadowKey key;
    ComPtr<ID2D1Bitmap1> bitmap;
    size_t bytes = 0;
};

// A mv_image_view uploaded to the current device (glyph atlas pages).
// LCD pages are stored as A8 (their max channel): Direct2D has no
// per-channel opacity masks, so subpixel atlases draw as grayscale here.
struct D2DImage {
    ComPtr<ID2D1Bitmap1> bitmap;
    uint64_t version = 0;
    int32_t width = 0;
    int32_t height = 0;
    uint32_t format = 0;
    size_t bytes = 0;
};
constexpr size_t kImageCacheBudget = 32U * 1024U * 1024U;

class D2DBackend final : public Backend {
  public:
    explicit D2DBackend(const mv_surface_desc &s)
        : surface_(s), hwnd_(static_cast<HWND>(s.native_window)),
          transparent_((s.flags & MV_SURFACE_FLAG_TRANSPARENT) != 0U) {}

    ~D2DBackend() override { release_device(); }

    uint32_t kind() const override { return MV_RENDER_BACKEND_DIRECT2D; }
    const char *description() const override { return description_; }
    bool transparent() const override { return transparent_; }

    mv_result init() {
        if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
            return MV_ERROR_INVALID_ARGUMENT;
        }
        // A device prepared by mv_render_prewarm while the window was made.
        ComPtr<ID2D1Factory1> factory;
        Prebuilt device;
        if (take_prewarm(factory, device)) {
            factory_ = std::move(factory);
            return create_device(&device);
        }
        D2D1_FACTORY_OPTIONS options{};
        options.debugLevel = D2D1_DEBUG_LEVEL_NONE;
        // Multi-threaded: the GPU comes back on a background thread, which
        // creates its Direct2D device from this factory (see GPU release).
        HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED,
                                       __uuidof(ID2D1Factory1), &options,
                                       reinterpret_cast<void **>(factory_.GetAddressOf()));
        if (failed(hr)) {
            return MV_ERROR_UNSUPPORTED; // Direct2D 1.1 missing (pre Windows 8)
        }
        return create_device();
    }

    mv_result resize(const mv_surface_desc &surface) override {
        surface_.pixel_width = surface.pixel_width;
        surface_.pixel_height = surface.pixel_height;
        surface_.dpi_scale = surface.dpi_scale;
        if (!device_ready_) {
            return create_device();
        }
        dc_->SetTarget(nullptr);
        back_buffer_.Reset();
        offscreen_.Reset();
        HRESULT hr = swap_chain_->ResizeBuffers(0, width(), height(), DXGI_FORMAT_UNKNOWN, 0);
        if (is_device_lost(hr)) {
            return recover();
        }
        if (failed(hr)) {
            return MV_ERROR_PLATFORM;
        }
        return create_targets();
    }

    mv_result begin_frame(const mv_irect &damage) override {
        (void)damage;
        if (!device_ready_) {
            const mv_result r = create_device();
            if (r != MV_OK) {
                return r;
            }
        }
        if (parked_) {
            resume_step();
        }
        frame_on_warp_after_release_ = parked_ && releases_ > 0 && !first_cpu_frame_measured_;
        frame_start_ = Clock::now();
        dc_->SetTarget(offscreen_.Get());
        dc_->BeginDraw();
        dc_->SetTransform(D2D1_MATRIX_3X2_F{1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f});
        dc_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        drawing_ = true;
        clip_pushed_ = false;
        return MV_OK;
    }

    mv_result end_frame(const mv_irect &damage) override {
        if (!drawing_) {
            return MV_ERROR_INVALID_STATE;
        }
        if (clip_pushed_) {
            dc_->PopAxisAlignedClip();
            clip_pushed_ = false;
        }
        drawing_ = false;
        HRESULT hr = dc_->EndDraw();
        if (is_device_lost(hr)) {
            return recover();
        }
        if (failed(hr)) {
            return MV_ERROR_PLATFORM;
        }

        const mv_irect full{0, 0, static_cast<int32_t>(width()), static_cast<int32_t>(height())};
        const mv_irect dirty = intersect(damage, full);
        // Refresh the whole back buffer: see "Damage" at the top.
        const mv_irect copy = full;
        if (copy.width > 0 && copy.height > 0) {
            dc_->SetTarget(back_buffer_.Get());
            dc_->BeginDraw();
            dc_->SetTransform(D2D1_MATRIX_3X2_F{1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f});
            const D2D1_POINT_2F at{static_cast<float>(copy.x), static_cast<float>(copy.y)};
            const D2D1_RECT_F src = to_rectf(copy);
            dc_->DrawImage(offscreen_.Get(), &at, &src, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR,
                           D2D1_COMPOSITE_MODE_SOURCE_COPY);
            hr = dc_->EndDraw();
            dc_->SetTarget(nullptr);
            if (is_device_lost(hr)) {
                return recover();
            }
            if (failed(hr)) {
                return MV_ERROR_PLATFORM;
            }
        }

        if (parked_) {
            slow_frames_ = ms_since(frame_start_) > kSlowFrameMs ? slow_frames_ + 1 : 0;
        }

        // Present1 with a sync interval of 1 waits until DWM has taken the frame
        // before, which paces a stream of frames. A frame after a pause, such as
        // the next typed letter, has nothing to pace, but would wait up to a
        // whole refresh. With 0 it is shown at the next refresh all the same,
        // instead of an older frame that is still waiting for it. (Tearing would
        // need DXGI_PRESENT_ALLOW_TEARING.)
        const double pause_ms = ms_since(last_frame_);
        const UINT sync_interval = show_pending_ || pause_ms > kPauseMs ? 0 : 1;
        // DWM may never have shown the frame before: then its damage counts too.
        const bool replaces = sync_interval == 0 && pause_ms < kSurelyShownMs;

        DXGI_PRESENT_PARAMETERS params{};
        RECT rect{dirty.x, dirty.y, dirty.x + dirty.width, dirty.y + dirty.height};
        const bool partial = !full_copy_pending_ && !replaces && dirty.width > 0 && dirty.height > 0 &&
                             (dirty.width < full.width || dirty.height < full.height);
        if (partial) {
            params.DirtyRectsCount = 1;
            params.pDirtyRects = &rect;
        }
        hr = swap_chain_->Present1(sync_interval, 0, &params);
        if (is_device_lost(hr)) {
            return recover();
        }
        if (failed(hr) && hr != static_cast<HRESULT>(DXGI_STATUS_OCCLUDED)) {
            return MV_ERROR_PLATFORM;
        }
        full_copy_pending_ = false;
        if (show_pending_ && show_swap_chain() != MV_OK) {
            return MV_ERROR_PLATFORM;
        }
        last_frame_ = Clock::now();
        drawn_since_release_ = true;
        if (frame_on_warp_after_release_) {
            first_cpu_frame_ms_ = ms_since(frame_start_);
            first_cpu_frame_measured_ = true;
            update_description();
        }
        return MV_OK;
    }

    void set_clip(const mv_irect &c) override {
        if (!drawing_) {
            return;
        }
        if (clip_pushed_) {
            dc_->PopAxisAlignedClip();
        }
        dc_->PushAxisAlignedClip(to_rectf(c), D2D1_ANTIALIAS_MODE_ALIASED);
        clip_pushed_ = true;
    }

    mv_result clear(const mv_color &color) override {
        // Clear honours the axis-aligned clip and writes (does not blend).
        mv_color c = color;
        if (!transparent_) {
            c.a = 1.0f;
        }
        dc_->Clear(to_d2d(c));
        return MV_OK;
    }

    mv_result fill_rounded_rect(const mv_rect &r, const mv_corner_radii &radii,
                                const mv_color &color) override {
        brush_->SetColor(to_d2d(color));
        const float s = surface_.dpi_scale;
        return fill_shape(dc_.Get(), r.x * s, r.y * s, r.width * s, r.height * s, radii, s,
                          brush_.Get());
    }

    mv_result fill_linear_gradient(const mv_rect &r, mv_point start, mv_point end,
                                   const StopList &stops) override {
        std::array<D2D1_GRADIENT_STOP, 64> d2d_stops{};
        const size_t count = std::min(stops.size(), d2d_stops.size());
        for (size_t i = 0; i < count; ++i) {
            d2d_stops[i].position = stops[i].offset;
            d2d_stops[i].color = to_d2d(stops[i].color);
        }
        ComPtr<ID2D1GradientStopCollection> collection;
        // GAMMA_2_2 interpolates in sRGB space like the other backends.
        HRESULT hr = dc_->CreateGradientStopCollection(d2d_stops.data(), static_cast<UINT32>(count),
                                                       D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
                                                       collection.GetAddressOf());
        if (failed(hr)) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        const float s = surface_.dpi_scale;
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props{};
        props.startPoint = D2D1_POINT_2F{start.x * s, start.y * s};
        props.endPoint = D2D1_POINT_2F{end.x * s, end.y * s};
        ComPtr<ID2D1LinearGradientBrush> brush;
        hr = dc_->CreateLinearGradientBrush(props, collection.Get(), brush.GetAddressOf());
        if (failed(hr)) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        dc_->FillRectangle(D2D1_RECT_F{r.x * s, r.y * s, (r.x + r.width) * s, (r.y + r.height) * s},
                           brush.Get());
        return MV_OK;
    }

    mv_result draw_shadow(const mv_rect &r, const mv_corner_radii &radii, float sigma,
                          mv_point offset, const mv_color &color) override {
        const float s = surface_.dpi_scale;
        const float sig = sigma * s;
        const mv_rect shape{r.x + offset.x, r.y + offset.y, r.width, r.height};
        if (sig < 0.5f) {
            return fill_rounded_rect(shape, radii, color);
        }
        const float x0 = shape.x * s;
        const float y0 = shape.y * s;
        const float ox = std::floor(x0);
        const float oy = std::floor(y0);
        ShadowKey key;
        key.frac_x = static_cast<int32_t>(std::lround((x0 - ox) * 4.0f));
        key.frac_y = static_cast<int32_t>(std::lround((y0 - oy) * 4.0f));
        key.width = static_cast<int32_t>(std::ceil(shape.width * s + 1.0f));
        key.height = static_cast<int32_t>(std::ceil(shape.height * s + 1.0f));
        key.radii = {static_cast<int32_t>(std::lround(radii.top_left * s * 4.0f)),
                     static_cast<int32_t>(std::lround(radii.top_right * s * 4.0f)),
                     static_cast<int32_t>(std::lround(radii.bottom_right * s * 4.0f)),
                     static_cast<int32_t>(std::lround(radii.bottom_left * s * 4.0f))};
        if (key.width <= 0 || key.height <= 0) {
            return MV_OK;
        }
        ID2D1Bitmap1 *mask = shadow_mask(key, shape.width * s, shape.height * s, radii, s);
        if (mask == nullptr) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        shadow_effect_->SetInput(0, mask);
        shadow_effect_->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, std::min(sig, 250.0f));
        const D2D1_VECTOR_4F tint{color.r, color.g, color.b, color.a};
        shadow_effect_->SetValue(D2D1_SHADOW_PROP_COLOR, tint);
        const D2D1_POINT_2F at{ox, oy};
        dc_->DrawImage(shadow_effect_.Get(), &at, nullptr, D2D1_INTERPOLATION_MODE_LINEAR,
                       D2D1_COMPOSITE_MODE_SOURCE_OVER);
        shadow_effect_->SetInput(0, nullptr);
        return MV_OK;
    }

  private:
    UINT width() const { return static_cast<UINT>(std::max(surface_.pixel_width, 1)); }
    UINT height() const { return static_cast<UINT>(std::max(surface_.pixel_height, 1)); }

    // Physical geometry; radii are logical and scaled by `s`.
    mv_result fill_shape(ID2D1DeviceContext *dc, float x, float y, float w, float h,
                         const mv_corner_radii &radii, float s, ID2D1Brush *brush) {
        const float tl = radii.top_left * s;
        const float tr = radii.top_right * s;
        const float br = radii.bottom_right * s;
        const float bl = radii.bottom_left * s;
        const D2D1_RECT_F rect{x, y, x + w, y + h};
        if (tl <= 0.0f && tr <= 0.0f && br <= 0.0f && bl <= 0.0f) {
            dc->FillRectangle(rect, brush);
            return MV_OK;
        }
        if (tl == tr && tr == br && br == bl) {
            dc->FillRoundedRectangle(D2D1_ROUNDED_RECT{rect, tl, tl}, brush);
            return MV_OK;
        }
        ComPtr<ID2D1PathGeometry> path;
        if (failed(factory_->CreatePathGeometry(path.GetAddressOf()))) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        ComPtr<ID2D1GeometrySink> sink;
        if (failed(path->Open(sink.GetAddressOf()))) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        const auto arc = [&sink](float ex, float ey, float radius) {
            if (radius > 0.0f) {
                sink->AddArc(D2D1_ARC_SEGMENT{D2D1_POINT_2F{ex, ey}, D2D1_SIZE_F{radius, radius},
                                              0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                              D2D1_ARC_SIZE_SMALL});
            }
        };
        sink->BeginFigure(D2D1_POINT_2F{x + tl, y}, D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(D2D1_POINT_2F{x + w - tr, y});
        arc(x + w, y + tr, tr);
        sink->AddLine(D2D1_POINT_2F{x + w, y + h - br});
        arc(x + w - br, y + h, br);
        sink->AddLine(D2D1_POINT_2F{x + bl, y + h});
        arc(x, y + h - bl, bl);
        sink->AddLine(D2D1_POINT_2F{x, y + tl});
        arc(x + tl, y, tl);
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (failed(sink->Close())) {
            return MV_ERROR_OUT_OF_MEMORY;
        }
        dc->FillGeometry(path.Get(), brush);
        return MV_OK;
    }

    ID2D1Bitmap1 *shadow_mask(const ShadowKey &key, float w, float h, const mv_corner_radii &radii,
                              float s) {
        for (auto it = shadow_cache_.begin(); it != shadow_cache_.end(); ++it) {
            if (it->key == key) {
                shadow_cache_.splice(shadow_cache_.begin(), shadow_cache_, it); // most recent first
                return shadow_cache_.front().bitmap.Get();
            }
        }
        D2D1_BITMAP_PROPERTIES1 props{};
        props.pixelFormat = D2D1_PIXEL_FORMAT{DXGI_FORMAT_A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
        props.dpiX = 96.0f;
        props.dpiY = 96.0f;
        props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
        if (!ensure_shadow_tools()) {
            return nullptr;
        }
        ComPtr<ID2D1Bitmap1> bitmap;
        const D2D1_SIZE_U size{static_cast<UINT32>(key.width), static_cast<UINT32>(key.height)};
        size_t bytes_per_pixel = 1;
        HRESULT hr = aux_dc_->CreateBitmap(size, nullptr, 0, &props, bitmap.GetAddressOf());
        if (failed(hr)) { // no A8 render targets on this driver: 4 bytes per pixel
            props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
            bytes_per_pixel = 4;
            hr = aux_dc_->CreateBitmap(size, nullptr, 0, &props, bitmap.GetAddressOf());
        }
        if (failed(hr)) {
            return nullptr;
        }
        const size_t bytes = static_cast<size_t>(size.width) * size.height * bytes_per_pixel;
        aux_dc_->SetTarget(bitmap.Get());
        aux_dc_->BeginDraw();
        aux_dc_->Clear(D2D1_COLOR_F{0.0f, 0.0f, 0.0f, 0.0f});
        aux_dc_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        const mv_result r = fill_shape(aux_dc_.Get(), static_cast<float>(key.frac_x) * 0.25f,
                                       static_cast<float>(key.frac_y) * 0.25f, w, h, radii, s,
                                       aux_brush_.Get());
        hr = aux_dc_->EndDraw();
        aux_dc_->SetTarget(nullptr);
        if (r != MV_OK || failed(hr)) {
            return nullptr;
        }
        while (!shadow_cache_.empty() &&
               (shadow_cache_.size() >= kShadowCacheSize || shadow_cache_bytes_ + bytes > kShadowCacheBytes)) {
            shadow_cache_bytes_ -= shadow_cache_.back().bytes;
            shadow_cache_.pop_back();
        }
        shadow_cache_.push_front(ShadowEntry{key, std::move(bitmap), bytes});
        shadow_cache_bytes_ += bytes;
        return shadow_cache_.front().bitmap.Get();
    }

  public:
    mv_result draw_image_quads(const mv_image_view &image, const mv_image_quad *quads, size_t count,
                               const mv_color &color) override {
        ID2D1Bitmap1 *bitmap = nullptr;
        if (const mv_result r = upload_image(image, bitmap); r != MV_OK) {
            return r;
        }
        if (image.format == MV_PIXEL_RGBA8_PREMUL) {
            for (size_t i = 0; i < count; ++i) {
                const mv_image_quad &q = quads[i];
                const D2D1_RECT_F dst = to_rectf(mv_irect{q.dst_x, q.dst_y, q.width, q.height});
                const D2D1_RECT_F src = to_rectf(mv_irect{q.src_x, q.src_y, q.width, q.height});
                dc_->DrawBitmap(bitmap, &dst, color.a, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, &src,
                                nullptr);
            }
            return MV_OK;
        }
        brush_->SetColor(to_d2d(color));
        dc_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED); // required by FillOpacityMask
        for (size_t i = 0; i < count; ++i) {
            const mv_image_quad &q = quads[i];
            const D2D1_RECT_F dst = to_rectf(mv_irect{q.dst_x, q.dst_y, q.width, q.height});
            const D2D1_RECT_F src = to_rectf(mv_irect{q.src_x, q.src_y, q.width, q.height});
            dc_->FillOpacityMask(bitmap, brush_.Get(), &dst, &src);
        }
        dc_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        return MV_OK;
    }

  private:
    mv_result upload_image(const mv_image_view &image, ID2D1Bitmap1 *&out) {
        auto it = image_cache_.find(image.id);
        if (it != image_cache_.end() &&
            (it->second.width != image.width || it->second.height != image.height ||
             it->second.format != image.format)) {
            image_cache_bytes_ -= it->second.bytes;
            image_cache_.erase(it);
            it = image_cache_.end();
        }
        const bool color = image.format == MV_PIXEL_RGBA8_PREMUL;
        const uint32_t bpp = color ? 4U : 1U;
        bool whole = false;
        if (it == image_cache_.end()) {
            const size_t bytes = static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * bpp;
            if (image_cache_bytes_ + bytes > kImageCacheBudget) {
                // Bitmaps already used in this frame stay alive: Direct2D
                // holds its own references until the batch is flushed.
                image_cache_.clear();
                image_cache_bytes_ = 0;
            }
            D2D1_BITMAP_PROPERTIES1 props{};
            props.pixelFormat.format = color ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_A8_UNORM;
            props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
            props.dpiX = 96.0f;
            props.dpiY = 96.0f;
            props.bitmapOptions = D2D1_BITMAP_OPTIONS_NONE;
            D2DImage entry;
            const HRESULT hr =
                dc_->CreateBitmap(D2D1_SIZE_U{static_cast<UINT32>(image.width), static_cast<UINT32>(image.height)},
                                  nullptr, 0, &props, entry.bitmap.GetAddressOf());
            if (failed(hr)) {
                return hr == E_OUTOFMEMORY ? MV_ERROR_OUT_OF_MEMORY : MV_ERROR_PLATFORM;
            }
            entry.width = image.width;
            entry.height = image.height;
            entry.format = image.format;
            entry.bytes = bytes;
            image_cache_bytes_ += bytes;
            it = image_cache_.emplace(image.id, std::move(entry)).first;
            whole = true;
        }
        D2DImage &entry = it->second;
        if (whole || entry.version != image.version) {
            mv_irect area{0, 0, image.width, image.height};
            if (!whole && entry.version == image.dirty_base_version) {
                const int32_t x0 = std::clamp(image.dirty.x, 0, image.width);
                const int32_t y0 = std::clamp(image.dirty.y, 0, image.height);
                const int32_t x1 = std::clamp(image.dirty.x + image.dirty.width, x0, image.width);
                const int32_t y1 = std::clamp(image.dirty.y + image.dirty.height, y0, image.height);
                area = mv_irect{x0, y0, x1 - x0, y1 - y0};
            }
            if (area.width > 0 && area.height > 0) {
                const uint8_t *src = image.pixels + static_cast<intptr_t>(area.y) * image.stride +
                                     static_cast<intptr_t>(area.x) * (image.format == MV_PIXEL_A8 ? 1 : 4);
                UINT32 pitch = static_cast<UINT32>(image.stride);
                if (image.format != MV_PIXEL_A8) {
                    // LCD -> A8 (max channel); RGBA -> BGRA.
                    staging_.resize(static_cast<size_t>(area.width) * static_cast<size_t>(area.height) * bpp);
                    for (int32_t y = 0; y < area.height; ++y) {
                        const uint8_t *row = src + static_cast<intptr_t>(y) * image.stride;
                        uint8_t *dst_row = staging_.data() + static_cast<size_t>(y) * static_cast<size_t>(area.width) * bpp;
                        for (int32_t x = 0; x < area.width; ++x) {
                            if (color) {
                                dst_row[x * 4 + 0] = row[x * 4 + 2];
                                dst_row[x * 4 + 1] = row[x * 4 + 1];
                                dst_row[x * 4 + 2] = row[x * 4 + 0];
                                dst_row[x * 4 + 3] = row[x * 4 + 3];
                            } else {
                                dst_row[x] = row[x * 4 + 3];
                            }
                        }
                    }
                    src = staging_.data();
                    pitch = static_cast<UINT32>(area.width) * bpp;
                }
                const D2D1_RECT_U dst{static_cast<UINT32>(area.x), static_cast<UINT32>(area.y),
                                      static_cast<UINT32>(area.x + area.width),
                                      static_cast<UINT32>(area.y + area.height)};
                if (failed(entry.bitmap->CopyFromMemory(&dst, src, pitch))) {
                    return MV_ERROR_PLATFORM;
                }
            }
            entry.version = image.version;
        }
        out = entry.bitmap.Get();
        return MV_OK;
    }

  public:
    void trim() override {
        if (!device_ready_ || drawing_) {
            return;
        }
        retired_ = DeviceObjects{}; // the device a switch left behind
        if (parked_ && gpu_thread_.joinable()) {
            // Drawing stopped before the GPU came back: drop it again.
            finish_gpu_thread();
            gpu_device_ = Prebuilt{};
        }
        trim_caches();
        maybe_release_gpu();
    }

  private:
    void trim_caches() {
        image_cache_.clear();
        image_cache_bytes_ = 0;
        staging_ = std::vector<uint8_t>();
        shadow_cache_.clear();
        shadow_cache_bytes_ = 0;
        shadow_effect_.Reset();
        aux_brush_.Reset();
        aux_dc_.Reset();
        d2d_device_->ClearResources(0);
        // IDXGIDevice3::Trim wants the D3D pipeline unbound first.
        ComPtr<ID3D11DeviceContext> context;
        d3d_->GetImmediateContext(context.GetAddressOf());
        if (context) {
            context->ClearState();
            context->Flush();
        }
        ComPtr<IDXGIDevice3> dxgi3;
        if (SUCCEEDED(d3d_.As(&dxgi3))) {
            dxgi3->Trim();
        }
    }

    // ---- GPU release while idle (see the top of the file) ----------------

    void maybe_release_gpu() {
        // MIYOV_GPU_RELEASE_ON_WARP=1 (tests): treat a WARP device as the
        // "GPU", so machines without one exercise the same path.
        // A window that is on the CPU device already gets a new one, without
        // the memory that drawing left in the old one.
        const bool renew = parked_;
        if (renew ? !drawn_since_release_ : (warp_ && !env_is("MIYOV_GPU_RELEASE_ON_WARP", "1"))) {
            return;
        }
        const double after = gpu_release_after_seconds();
        if (after < 0.0) {
            return;
        }
        const bool minimized = IsIconic(hwnd_) != FALSE;
        const bool background = GetForegroundWindow() != hwnd_;
        const double idle = ms_since(last_frame_) / 1000.0;
        if (idle < after && (renew || (!minimized && !background))) {
            return;
        }
        const Clock::time_point t0 = Clock::now();
        Prebuilt warp;
        if (failed(prebuild(factory_.Get(), true, transparent_, width(), height(), warp))) {
            return;
        }
        if (switch_device(std::move(warp), true) != MV_OK) {
            return;
        }
        drawn_since_release_ = false;
        if (renew) {
            trim_caches();
            return;
        }
        parked_ = true;
        ++releases_;
        release_ms_ = ms_since(t0);
        release_reason_ = minimized ? "minimized" : background ? "in the background" : "idle";
        first_cpu_frame_measured_ = false;
        trim_caches();
        update_description();
    }

    // Called at the start of each frame while parked on WARP: creates the GPU
    // device when it is needed, and switches to it when it is ready.
    void resume_step() {
        if (!gpu_thread_.joinable()) {
            ++stream_frames_;
            bool stream = false;
            if (ms_since(stream_start_) >= kStreamMs) {
                stream = stream_frames_ >= kStreamFrames;
                stream_start_ = Clock::now();
                stream_frames_ = 0;
            }
            if (stream || slow_frames_ >= kSlowFrames ||
                static_cast<uint64_t>(width()) * height() > kLargeWindow) {
                start_gpu_thread(); // this frame draws on WARP right away
            }
            return;
        }
        if (!gpu_ready_.load(std::memory_order_acquire)) {
            return; // still coming back: keep drawing on WARP
        }
        finish_gpu_thread();
        Prebuilt device = std::move(gpu_device_);
        gpu_device_ = Prebuilt{};
        if (!device.dc) {
            return; // no GPU after all: stay on WARP
        }
        const Clock::time_point t0 = Clock::now();
        if (switch_device(std::move(device), false) == MV_OK) {
            parked_ = false;
            ++returns_;
            switch_ms_ = ms_since(t0);
            update_description();
        }
    }

    void start_gpu_thread() {
        gpu_ready_.store(false, std::memory_order_relaxed);
        gpu_cancel_.store(false, std::memory_order_relaxed);
        HWND hwnd = hwnd_;
        ID2D1Factory1 *factory = factory_.Get();
        const bool transparent = transparent_;
        const UINT w = width();
        const UINT h = height();
        gpu_thread_ = std::thread([this, hwnd, factory, transparent, w, h] {
            const Clock::time_point t0 = Clock::now();
            Prebuilt device;
            if (failed(prebuild(factory, false, transparent, w, h, device))) {
                device = Prebuilt{};
            }
            gpu_create_ms_ = ms_since(t0);
            gpu_device_ = std::move(device);
            gpu_ready_.store(true, std::memory_order_release);
            if (!gpu_cancel_.load(std::memory_order_acquire)) {
                // Wake the loop for a 1 px frame that switches back.
                const RECT one{0, 0, 1, 1};
                InvalidateRect(hwnd, &one, FALSE);
            }
        });
    }

    void finish_gpu_thread() {
        if (gpu_thread_.joinable()) {
            gpu_cancel_.store(true, std::memory_order_release);
            gpu_thread_.join();
        }
        gpu_ready_.store(false, std::memory_order_relaxed);
    }

    // Read the persistent frame back to memory (premultiplied BGRA).
    bool read_offscreen(std::vector<uint8_t> &pixels, UINT32 &pitch, D2D1_SIZE_U &size) {
        if (!offscreen_ || !dc_) {
            return false;
        }
        size = offscreen_->GetPixelSize();
        if (size.width == 0 || size.height == 0) {
            return false;
        }
        D2D1_BITMAP_PROPERTIES1 props{};
        props.pixelFormat = D2D1_PIXEL_FORMAT{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
        props.dpiX = 96.0f;
        props.dpiY = 96.0f;
        props.bitmapOptions = D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
        ComPtr<ID2D1Bitmap1> cpu;
        if (failed(dc_->CreateBitmap(size, nullptr, 0, &props, cpu.GetAddressOf()))) {
            return false;
        }
        const D2D1_POINT_2U origin{0, 0};
        if (failed(cpu->CopyFromBitmap(&origin, offscreen_.Get(), nullptr))) {
            return false;
        }
        D2D1_MAPPED_RECT mapped{};
        if (failed(cpu->Map(D2D1_MAP_OPTIONS_READ, &mapped))) {
            return false;
        }
        pitch = size.width * 4U;
        pixels.resize(static_cast<size_t>(pitch) * size.height);
        for (UINT32 y = 0; y < size.height; ++y) {
            std::memcpy(pixels.data() + static_cast<size_t>(y) * pitch,
                        mapped.bits + static_cast<size_t>(y) * mapped.pitch, pitch);
        }
        cpu->Unmap();
        return true;
    }

    // Everything on one D3D device that a switch needs, prepared off the
    // window thread when the GPU comes back (driver start-up, Direct2D
    // device, swap chain and bitmaps are the slow part). The window thread
    // only adopts it, unless the window was resized in the meantime.
    struct Prebuilt {
        ComPtr<ID3D11Device> d3d;
        ComPtr<ID2D1Device> d2d_device;
        ComPtr<ID2D1DeviceContext> dc;
        ComPtr<ID2D1SolidColorBrush> brush;
        ComPtr<IDXGISwapChain1> swap_chain;
        ComPtr<ID2D1Bitmap1> back_buffer;
        ComPtr<ID2D1Bitmap1> offscreen;
        UINT width = 0;
        UINT height = 0;
        bool warp = false;
    };

    // A composition swap chain and the two bitmaps (back buffer, persistent
    // offscreen frame) for one size.
    static HRESULT make_chain_and_targets(ID3D11Device *d3d, ID2D1DeviceContext *dc, UINT w, UINT h,
                                          bool transparent, bool warp, ComPtr<IDXGISwapChain1> &swap,
                                          ComPtr<ID2D1Bitmap1> &back, ComPtr<ID2D1Bitmap1> &off) {
        ComPtr<IDXGIDevice> dxgi_device;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> dxgi_factory;
        HRESULT hr = d3d->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void **>(dxgi_device.GetAddressOf()));
        if (SUCCEEDED(hr)) {
            hr = dxgi_device->GetAdapter(adapter.GetAddressOf());
        }
        if (SUCCEEDED(hr)) {
            hr = adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void **>(dxgi_factory.GetAddressOf()));
        }
        if (failed(hr)) {
            return hr;
        }
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = w;
        desc.Height = h;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        // One on the screen, one on its way, one to draw into: with two, even a
        // frame with sync interval 0 waits for DWM to give one back. On the CPU
        // device, which idle windows use, buffers are this process's memory, so two.
        desc.BufferCount = warp ? 2 : 3;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.Scaling = DXGI_SCALING_STRETCH; // required for composition swap chains
        desc.AlphaMode = transparent ? DXGI_ALPHA_MODE_PREMULTIPLIED : DXGI_ALPHA_MODE_IGNORE;
        swap.Reset();
        hr = dxgi_factory->CreateSwapChainForComposition(d3d, &desc, nullptr, swap.GetAddressOf());
        if (failed(hr)) {
            return hr;
        }
        return make_targets(dc, swap.Get(), w, h, transparent, back, off);
    }

    static HRESULT make_targets(ID2D1DeviceContext *dc, IDXGISwapChain1 *swap, UINT w, UINT h, bool transparent,
                                ComPtr<ID2D1Bitmap1> &back, ComPtr<ID2D1Bitmap1> &off) {
        ComPtr<IDXGISurface> surface;
        HRESULT hr = swap->GetBuffer(0, __uuidof(IDXGISurface), reinterpret_cast<void **>(surface.GetAddressOf()));
        if (failed(hr)) {
            return hr;
        }
        D2D1_BITMAP_PROPERTIES1 props{};
        props.pixelFormat = D2D1_PIXEL_FORMAT{DXGI_FORMAT_B8G8R8A8_UNORM,
                                              transparent ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE};
        props.dpiX = 96.0f;
        props.dpiY = 96.0f;
        props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
        back.Reset();
        hr = dc->CreateBitmapFromDxgiSurface(surface.Get(), &props, back.GetAddressOf());
        if (failed(hr)) {
            return hr;
        }
        props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
        props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
        off.Reset();
        return dc->CreateBitmap(D2D1_SIZE_U{w, h}, nullptr, 0, &props, off.GetAddressOf());
    }

    // The device part of Prebuilt (no swap chain when w or h is 0).
    static HRESULT prebuild(ID2D1Factory1 *factory, bool want_warp, bool transparent, UINT w, UINT h,
                            Prebuilt &out) {
        HRESULT hr = create_d3d(want_warp, out.d3d, out.warp);
        if (failed(hr)) {
            return hr;
        }
        ComPtr<IDXGIDevice> dxgi_device;
        hr = out.d3d.As(&dxgi_device);
        if (SUCCEEDED(hr)) {
            ComPtr<IDXGIDevice1> dxgi_device1;
            if (SUCCEEDED(out.d3d.As(&dxgi_device1))) {
                dxgi_device1->SetMaximumFrameLatency(1); // one queued frame, not three
            }
            hr = factory->CreateDevice(dxgi_device.Get(), out.d2d_device.GetAddressOf());
        }
        if (SUCCEEDED(hr)) {
            hr = out.d2d_device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, out.dc.GetAddressOf());
        }
        if (SUCCEEDED(hr)) {
            out.dc->SetDpi(96.0f, 96.0f);
            out.dc->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
            hr = out.dc->CreateSolidColorBrush(D2D1_COLOR_F{0.0f, 0.0f, 0.0f, 1.0f}, out.brush.GetAddressOf());
        }
        if (SUCCEEDED(hr) && w > 0 && h > 0) {
            hr = make_chain_and_targets(out.d3d.Get(), out.dc.Get(), w, h, transparent, out.warp, out.swap_chain,
                                        out.back_buffer, out.offscreen);
            out.width = w;
            out.height = h;
        }
        return hr;
    }

  public:
    // ---- mv_render_prewarm ------------------------------------------------
    // Creating the D3D device is most of a window's start-up on Windows
    // (30-40 ms on a discrete GPU). mv_render_prewarm starts it on a thread
    // while the caller creates the window and loads fonts; the first canvas
    // adopts it. The swap chain needs the window's size, so it is made then.
    struct Prewarm {
        std::mutex mutex;
        std::thread thread;
        bool started = false;
        bool taken = false;
        ComPtr<ID2D1Factory1> factory; // written by the thread, read after join
        Prebuilt device;
        Prewarm() = default;
        Prewarm(const Prewarm &) = delete;
        Prewarm &operator=(const Prewarm &) = delete;
        ~Prewarm() {
            if (thread.joinable()) {
                thread.join();
            }
        }
    };
    static Prewarm &prewarm_state() {
        static Prewarm p;
        return p;
    }
    static void start_prewarm() {
        Prewarm &p = prewarm_state();
        const std::lock_guard<std::mutex> lock(p.mutex);
        if (p.started) {
            return;
        }
        p.started = true;
        try {
            p.thread = std::thread([&p] {
                D2D1_FACTORY_OPTIONS options{};
                options.debugLevel = D2D1_DEBUG_LEVEL_NONE;
                ComPtr<ID2D1Factory1> factory;
                if (failed(D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, __uuidof(ID2D1Factory1), &options,
                                             reinterpret_cast<void **>(factory.GetAddressOf())))) {
                    return;
                }
                Prebuilt device;
                if (failed(prebuild(factory.Get(), starts_without_gpu(), false, 0, 0, device))) {
                    return; // the canvas tries again itself and reports why
                }
                p.factory = std::move(factory);
                p.device = std::move(device);
            });
        } catch (const std::system_error &) {
            p.taken = true; // no thread: the canvas creates its own device
        }
    }
    // The prewarmed factory and device, waiting for them if needed. False
    // when there was no prewarm, it failed, or a canvas already took it.
    static bool take_prewarm(ComPtr<ID2D1Factory1> &factory, Prebuilt &device) {
        Prewarm &p = prewarm_state();
        const std::lock_guard<std::mutex> lock(p.mutex);
        if (!p.started || p.taken) {
            return false;
        }
        p.taken = true;
        if (p.thread.joinable()) {
            p.thread.join();
        }
        if (!p.factory || !p.device.d3d || !p.device.dc || !p.device.brush) {
            p.factory.Reset();
            p.device = Prebuilt{};
            return false;
        }
        factory = std::move(p.factory);
        device = std::move(p.device);
        return true;
    }

  private:
    struct DeviceObjects {
        ComPtr<ID3D11Device> d3d;
        ComPtr<ID2D1Device> d2d_device;
        ComPtr<ID2D1DeviceContext> dc;
        ComPtr<ID2D1SolidColorBrush> brush;
        ComPtr<IDXGISwapChain1> swap_chain;
        ComPtr<ID2D1Bitmap1> back_buffer;
        ComPtr<ID2D1Bitmap1> offscreen;
        bool warp = false;
    };

    DeviceObjects take_objects() {
        DeviceObjects o;
        o.d3d = std::move(d3d_);
        o.d2d_device = std::move(d2d_device_);
        o.dc = std::move(dc_);
        o.brush = std::move(brush_);
        o.swap_chain = std::move(swap_chain_);
        o.back_buffer = std::move(back_buffer_);
        o.offscreen = std::move(offscreen_);
        o.warp = warp_;
        return o;
    }

    void put_objects(DeviceObjects &&o) {
        d3d_ = std::move(o.d3d);
        d2d_device_ = std::move(o.d2d_device);
        dc_ = std::move(o.dc);
        brush_ = std::move(o.brush);
        swap_chain_ = std::move(o.swap_chain);
        back_buffer_ = std::move(o.back_buffer);
        offscreen_ = std::move(o.offscreen);
        warp_ = o.warp;
    }

    void drop_shadow_tools() {
        image_cache_.clear(); // bitmaps belong to the old device
        image_cache_bytes_ = 0;
        shadow_cache_.clear();
        shadow_cache_bytes_ = 0;
        shadow_effect_.Reset();
        aux_brush_.Reset();
        aux_dc_.Reset();
    }

    // Move the window onto another device without a blank frame: the new
    // swap chain shows the same pixels before DirectComposition switches
    // to it, and only then is the old device released.
    // wait: hold the window thread until DWM shows the new swap chain and
    // release the old device now (going idle). Otherwise (called at the start
    // of a frame) the frame itself is the first one of the new swap chain, and
    // end_frame() switches to it: a frame presented here as well would make it
    // wait for DWM, 20 ms on a 64 Hz screen. The old objects stay until the
    // next trim.
    mv_result switch_device(Prebuilt device, bool wait) {
        std::vector<uint8_t> pixels;
        UINT32 pitch = 0;
        D2D1_SIZE_U size{};
        const bool have_pixels = read_offscreen(pixels, pitch, size);
        drop_shadow_tools();
        if (dc_) {
            dc_->SetTarget(nullptr);
        }
        DeviceObjects old = take_objects();
        mv_result r = build_objects(std::move(device));
        if (r == MV_OK) {
            const D2D1_SIZE_U now = offscreen_->GetPixelSize();
            if (have_pixels && now.width == size.width && now.height == size.height) {
                offscreen_->CopyFromMemory(nullptr, pixels.data(), pitch);
            } else {
                InvalidateRect(hwnd_, nullptr, FALSE); // size changed: repaint all
            }
            show_pending_ = !wait;
            if (wait) {
                r = present_full();
            }
        }
        if (r == MV_OK && wait) {
            r = show_swap_chain();
            if (r == MV_OK) {
                dcomp_->WaitForCommitCompletion();
            }
        }
        if (r != MV_OK) {
            if (dc_) {
                dc_->SetTarget(nullptr);
            }
            DeviceObjects discard = take_objects();
            put_objects(std::move(old));
            return r;
        }
        if (!wait) {
            retired_ = std::move(old);
        }
        return MV_OK; // otherwise `old` (and with it the previous device) goes here
    }

    // DirectComposition shows the current swap chain from now on.
    mv_result show_swap_chain() {
        show_pending_ = false;
        return failed(dcomp_visual_->SetContent(swap_chain_.Get())) || failed(dcomp_->Commit()) ? MV_ERROR_PLATFORM
                                                                                                : MV_OK;
    }

    // Copy the whole persistent frame to the back buffer and present it.
    mv_result present_full() {
        dc_->SetTarget(back_buffer_.Get());
        dc_->BeginDraw();
        dc_->SetTransform(D2D1_MATRIX_3X2_F{1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f});
        const D2D1_POINT_2F at{0.0f, 0.0f};
        dc_->DrawImage(offscreen_.Get(), &at, nullptr, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR,
                       D2D1_COMPOSITE_MODE_SOURCE_COPY);
        HRESULT hr = dc_->EndDraw();
        dc_->SetTarget(nullptr);
        if (failed(hr)) {
            return MV_ERROR_PLATFORM;
        }
        DXGI_PRESENT_PARAMETERS params{};
        hr = swap_chain_->Present1(0, 0, &params);
        if (failed(hr) && hr != static_cast<HRESULT>(DXGI_STATUS_OCCLUDED)) {
            return MV_ERROR_PLATFORM;
        }
        full_copy_pending_ = false;
        return MV_OK;
    }

    void update_description() {
        const char *mode = parked_ && releases_ == 0 ? "warp, GPU not needed yet"
                           : parked_ ? "warp, GPU released while idle"
                           : warp_ ? "warp" : "hardware";
        int n = std::snprintf(description_, sizeof(description_), "direct2d (%s%s)", mode,
                              transparent_ ? ", composition" : "");
        if (releases_ > 0 && n > 0 && static_cast<size_t>(n) < sizeof(description_)) {
            n += std::snprintf(description_ + n, sizeof(description_) - static_cast<size_t>(n),
                               "; GPU released %d time(s), last when %s, in %.1f ms", releases_,
                               release_reason_, release_ms_);
        }
        if (first_cpu_frame_measured_ && n > 0 && static_cast<size_t>(n) < sizeof(description_)) {
            n += std::snprintf(description_ + n, sizeof(description_) - static_cast<size_t>(n),
                               "; first frame after it drawn on the CPU in %.1f ms", first_cpu_frame_ms_);
        }
        if (returns_ > 0 && n > 0 && static_cast<size_t>(n) < sizeof(description_)) {
            std::snprintf(description_ + n, sizeof(description_) - static_cast<size_t>(n),
                          "; GPU came back %d time(s), last restart %.1f ms on a background thread, "
                          "window thread blocked %.1f ms by the switch",
                          returns_, gpu_create_ms_, switch_ms_);
        }
    }

    // The second device context, its brush and the shadow effect are only
    // needed while shadows are drawn: made on first use, dropped by trim()
    // so an idle window does not keep their driver state.
    bool ensure_shadow_tools() {
        if (aux_dc_ && aux_brush_ && shadow_effect_) {
            return true;
        }
        if (!aux_dc_) {
            if (failed(d2d_device_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
                                                        aux_dc_.GetAddressOf()))) {
                return false;
            }
            aux_dc_->SetDpi(96.0f, 96.0f);
            aux_dc_->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
        }
        if (!aux_brush_ && failed(aux_dc_->CreateSolidColorBrush(D2D1_COLOR_F{1.0f, 1.0f, 1.0f, 1.0f},
                                                                 aux_brush_.GetAddressOf()))) {
            return false;
        }
        if (!shadow_effect_ && failed(dc_->CreateEffect(CLSID_D2D1Shadow, shadow_effect_.GetAddressOf()))) {
            return false;
        }
        return true;
    }

    // `ready`: a device already made (prewarm); built here when null.
    mv_result create_device(Prebuilt *ready = nullptr) {
        release_device();
        Prebuilt device;
        if (ready != nullptr) {
            device = std::move(*ready);
        } else if (failed(prebuild(factory_.Get(), starts_without_gpu(), transparent_, width(), height(), device))) {
            return device.d3d ? MV_ERROR_PLATFORM : MV_ERROR_UNSUPPORTED;
        }
        mv_result r = build_objects(std::move(device));
        if (r == MV_OK) {
            r = attach_dcomp();
        }
        if (r != MV_OK) {
            return r;
        }
        last_frame_ = Clock::now();
        stream_start_ = last_frame_;
        stream_frames_ = 0;
        slow_frames_ = 0;
        drawn_since_release_ = true;
        device_ready_ = true;
        parked_ = warp_ && starts_without_gpu();
        update_description();
        return MV_OK;
    }

    // Everything that belongs to one D3D device: Direct2D device and
    // context, the swap chain and both bitmaps. DirectComposition is not
    // part of it (attach_dcomp), so devices can be swapped under it.
    mv_result build_objects(Prebuilt device) {
        if (!device.dc || !device.brush) {
            return MV_ERROR_PLATFORM;
        }
        d3d_ = std::move(device.d3d);
        d2d_device_ = std::move(device.d2d_device);
        dc_ = std::move(device.dc);
        brush_ = std::move(device.brush);
        warp_ = device.warp;
        if (device.swap_chain && device.width == width() && device.height == height()) {
            swap_chain_ = std::move(device.swap_chain);
            back_buffer_ = std::move(device.back_buffer);
            offscreen_ = std::move(device.offscreen);
        } else if (failed(make_chain_and_targets(d3d_.Get(), dc_.Get(), width(), height(), transparent_,
                                                 warp_, swap_chain_, back_buffer_, offscreen_))) {
            return MV_ERROR_PLATFORM;
        }
        full_copy_pending_ = true;
        return MV_OK;
    }

    // The DirectComposition device has no rendering device of its own: its
    // only content is the swap chain, whichever device made it.
    mv_result attach_dcomp() {
        if (!dcomp_) {
            if (failed(DCompositionCreateDevice(nullptr, __uuidof(IDCompositionDevice),
                                                reinterpret_cast<void **>(dcomp_.GetAddressOf()))) ||
                failed(dcomp_->CreateTargetForHwnd(hwnd_, TRUE, dcomp_target_.GetAddressOf())) ||
                failed(dcomp_->CreateVisual(dcomp_visual_.GetAddressOf())) ||
                failed(dcomp_target_->SetRoot(dcomp_visual_.Get()))) {
                return MV_ERROR_PLATFORM;
            }
        }
        return show_swap_chain();
    }

    mv_result create_targets() {
        if (failed(make_targets(dc_.Get(), swap_chain_.Get(), width(), height(), transparent_, back_buffer_,
                                offscreen_))) {
            return MV_ERROR_PLATFORM;
        }
        full_copy_pending_ = true;
        return MV_OK;
    }

    void release_device() {
        finish_gpu_thread();
        gpu_device_ = Prebuilt{};
        retired_ = DeviceObjects{};
        parked_ = false;
        device_ready_ = false;
        drawing_ = false;
        clip_pushed_ = false;
        image_cache_.clear();
        image_cache_bytes_ = 0;
        shadow_cache_.clear();
        shadow_cache_bytes_ = 0;
        if (dc_) {
            dc_->SetTarget(nullptr);
        }
        shadow_effect_.Reset();
        brush_.Reset();
        aux_brush_.Reset();
        offscreen_.Reset();
        back_buffer_.Reset();
        dcomp_visual_.Reset();
        dcomp_target_.Reset();
        dcomp_.Reset();
        swap_chain_.Reset();
        aux_dc_.Reset();
        dc_.Reset();
        d2d_device_.Reset();
        d3d_.Reset();
    }

    // Rebuild everything after device loss and ask the window for a full
    // repaint; the frame that hit the loss is dropped.
    mv_result recover() {
        const mv_result r = create_device();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return r;
    }

    mv_surface_desc surface_;
    HWND hwnd_;
    bool transparent_;
    bool device_ready_ = false;
    bool drawing_ = false;
    bool clip_pushed_ = false;
    bool full_copy_pending_ = true;
    bool show_pending_ = false; // the swap chain is new, see switch_device
    bool warp_ = false;
    char description_[320] = "direct2d";

    // GPU release while idle.
    bool parked_ = false; // on WARP because the GPU is not needed or was released
    // A stream of frames: 40 a second, so a key that is held down (at most 30 a
    // second) is none, and a 60 Hz animation that misses some frames is one.
    static constexpr double kStreamMs = 300.0;
    static constexpr int kStreamFrames = 12;
    static constexpr uint64_t kLargeWindow = 4'000'000; // pixels; every frame copies all of them
    static constexpr double kSlowFrameMs = 4.0; // half of a frame at 120 Hz
    static constexpr int kSlowFrames = 5;       // in a row: the first ones are slower
    Clock::time_point stream_start_ = Clock::now();
    int stream_frames_ = 0;
    int slow_frames_ = 0;
    bool drawn_since_release_ = true;
    Clock::time_point last_frame_ = Clock::now();
    static constexpr double kPauseMs = 17.0;        // longer than one frame at 60 Hz
    static constexpr double kSurelyShownMs = 100.0; // even on a slow screen
    Clock::time_point frame_start_{};
    bool frame_on_warp_after_release_ = false;
    bool first_cpu_frame_measured_ = false;
    double first_cpu_frame_ms_ = 0.0;
    int releases_ = 0;
    int returns_ = 0;
    double release_ms_ = 0.0;
    double switch_ms_ = 0.0;
    const char *release_reason_ = "idle";
    std::thread gpu_thread_;
    std::atomic<bool> gpu_ready_{false};
    std::atomic<bool> gpu_cancel_{false};
    Prebuilt gpu_device_; // written by gpu_thread_ before gpu_ready_
    DeviceObjects retired_; // previous device after a switch back, until trim
    double gpu_create_ms_ = 0.0;

    ComPtr<ID2D1Factory1> factory_;
    ComPtr<ID3D11Device> d3d_;
    ComPtr<ID2D1Device> d2d_device_;
    ComPtr<ID2D1DeviceContext> dc_;
    ComPtr<ID2D1DeviceContext> aux_dc_;
    ComPtr<IDXGISwapChain1> swap_chain_;
    ComPtr<IDCompositionDevice> dcomp_;
    ComPtr<IDCompositionTarget> dcomp_target_;
    ComPtr<IDCompositionVisual> dcomp_visual_;
    ComPtr<ID2D1Bitmap1> back_buffer_;
    ComPtr<ID2D1Bitmap1> offscreen_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    ComPtr<ID2D1SolidColorBrush> aux_brush_;
    ComPtr<ID2D1Effect> shadow_effect_;
    std::list<ShadowEntry> shadow_cache_;
    size_t shadow_cache_bytes_ = 0;
    std::unordered_map<uint64_t, D2DImage> image_cache_;
    size_t image_cache_bytes_ = 0;
    std::vector<uint8_t> staging_;
};

} // namespace

void start_d2d_prewarm() { D2DBackend::start_prewarm(); }

BackendResult create_d2d_backend(const mv_surface_desc &surface) {
    if (surface.kind != MV_SURFACE_WIN32) {
        return BackendResult{nullptr, MV_ERROR_UNSUPPORTED};
    }
    try {
        auto backend = std::make_unique<D2DBackend>(surface);
        const mv_result r = backend->init();
        if (r != MV_OK) {
            return BackendResult{nullptr, r};
        }
        return BackendResult{std::move(backend), MV_OK};
    } catch (const std::bad_alloc &) {
        return BackendResult{nullptr, MV_ERROR_OUT_OF_MEMORY};
    }
}

} // namespace miyov::render

#else // !_WIN32

namespace miyov::render {

void start_d2d_prewarm() {}

BackendResult create_d2d_backend(const mv_surface_desc &surface) {
    (void)surface;
    return BackendResult{nullptr, MV_ERROR_UNSUPPORTED};
}

} // namespace miyov::render

#endif
