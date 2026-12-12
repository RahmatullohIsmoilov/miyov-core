// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-render Direct2D backend (Windows).
//
// Device: D3D11 with BGRA support, hardware first and WARP as the fallback,
// shared by a Direct2D 1.1 device context.
//
// Presentation: a DXGI flip-sequential swap chain. Opaque windows use
// CreateSwapChainForHwnd; VX_SURFACE_FLAG_TRANSPARENT windows (created with
// WS_EX_NOREDIRECTIONBITMAP by vexel-window) use CreateSwapChainForComposition
// with premultiplied alpha, attached to the HWND through DirectComposition so
// the DWM acrylic backdrop shows through translucent pixels.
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
// Memory: trim() (vx_canvas_trim, called by the app once it goes idle)
// drops the shadow cache, Direct2D's internal caches and the driver's
// staging memory (IDXGIDevice3::Trim). Without it, a maximize or a live
// resize left the private working set at 30+ MB long after the window went
// idle, against 10 MB at startup.
//
// Device loss (driver update, TDR, adapter removal) recreates every resource
// and invalidates the HWND so vexel-window posts a full repaint.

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
#include <cmath>
#include <cstdio>
#include <cstring>
#include <list>
#include <new>

namespace vexel::render {
namespace {

using Microsoft::WRL::ComPtr;

constexpr bool failed(HRESULT hr) { return hr < 0; }

constexpr size_t kShadowCacheSize = 16;
constexpr size_t kShadowCacheBytes = size_t{4} << 20;

D2D1_COLOR_F to_d2d(const vx_color &c) { return D2D1_COLOR_F{c.r, c.g, c.b, c.a}; }

D2D1_RECT_F to_rectf(const vx_irect &r) {
    return D2D1_RECT_F{static_cast<float>(r.x), static_cast<float>(r.y),
                       static_cast<float>(r.x + r.width), static_cast<float>(r.y + r.height)};
}

vx_irect intersect(const vx_irect &a, const vx_irect &b) {
    const int32_t x0 = std::max(a.x, b.x);
    const int32_t y0 = std::max(a.y, b.y);
    const int32_t x1 = std::min(a.x + a.width, b.x + b.width);
    const int32_t y1 = std::min(a.y + a.height, b.y + b.height);
    if (x1 <= x0 || y1 <= y0) {
        return vx_irect{0, 0, 0, 0};
    }
    return vx_irect{x0, y0, x1 - x0, y1 - y0};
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

class D2DBackend final : public Backend {
  public:
    explicit D2DBackend(const vx_surface_desc &s)
        : surface_(s), hwnd_(static_cast<HWND>(s.native_window)),
          transparent_((s.flags & VX_SURFACE_FLAG_TRANSPARENT) != 0U) {}

    ~D2DBackend() override { release_device(); }

    uint32_t kind() const override { return VX_RENDER_BACKEND_DIRECT2D; }
    const char *description() const override { return description_; }
    bool transparent() const override { return transparent_; }

    vx_result init() {
        if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
            return VX_ERROR_INVALID_ARGUMENT;
        }
        D2D1_FACTORY_OPTIONS options{};
        options.debugLevel = D2D1_DEBUG_LEVEL_NONE;
        HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                       __uuidof(ID2D1Factory1), &options,
                                       reinterpret_cast<void **>(factory_.GetAddressOf()));
        if (failed(hr)) {
            return VX_ERROR_UNSUPPORTED; // Direct2D 1.1 missing (pre Windows 8)
        }
        return create_device();
    }

    vx_result resize(const vx_surface_desc &surface) override {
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
            return VX_ERROR_PLATFORM;
        }
        return create_targets();
    }

    vx_result begin_frame(const vx_irect &damage) override {
        (void)damage;
        if (!device_ready_) {
            const vx_result r = create_device();
            if (r != VX_OK) {
                return r;
            }
        }
        dc_->SetTarget(offscreen_.Get());
        dc_->BeginDraw();
        dc_->SetTransform(D2D1_MATRIX_3X2_F{1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f});
        dc_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        drawing_ = true;
        clip_pushed_ = false;
        return VX_OK;
    }

    vx_result end_frame(const vx_irect &damage) override {
        if (!drawing_) {
            return VX_ERROR_INVALID_STATE;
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
            return VX_ERROR_PLATFORM;
        }

        const vx_irect full{0, 0, static_cast<int32_t>(width()), static_cast<int32_t>(height())};
        const vx_irect dirty = intersect(damage, full);
        // Refresh the whole back buffer: see "Damage" at the top.
        const vx_irect copy = full;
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
                return VX_ERROR_PLATFORM;
            }
        }

        DXGI_PRESENT_PARAMETERS params{};
        RECT rect{dirty.x, dirty.y, dirty.x + dirty.width, dirty.y + dirty.height};
        const bool partial = !full_copy_pending_ && dirty.width > 0 && dirty.height > 0 &&
                             (dirty.width < full.width || dirty.height < full.height);
        if (partial) {
            params.DirtyRectsCount = 1;
            params.pDirtyRects = &rect;
        }
        hr = swap_chain_->Present1(1, 0, &params);
        if (is_device_lost(hr)) {
            return recover();
        }
        if (failed(hr) && hr != static_cast<HRESULT>(DXGI_STATUS_OCCLUDED)) {
            return VX_ERROR_PLATFORM;
        }
        full_copy_pending_ = false;
        return VX_OK;
    }

    void set_clip(const vx_irect &c) override {
        if (!drawing_) {
            return;
        }
        if (clip_pushed_) {
            dc_->PopAxisAlignedClip();
        }
        dc_->PushAxisAlignedClip(to_rectf(c), D2D1_ANTIALIAS_MODE_ALIASED);
        clip_pushed_ = true;
    }

    vx_result clear(const vx_color &color) override {
        // Clear honours the axis-aligned clip and writes (does not blend).
        vx_color c = color;
        if (!transparent_) {
            c.a = 1.0f;
        }
        dc_->Clear(to_d2d(c));
        return VX_OK;
    }

    vx_result fill_rounded_rect(const vx_rect &r, const vx_corner_radii &radii,
                                const vx_color &color) override {
        brush_->SetColor(to_d2d(color));
        const float s = surface_.dpi_scale;
        return fill_shape(dc_.Get(), r.x * s, r.y * s, r.width * s, r.height * s, radii, s,
                          brush_.Get());
    }

    vx_result fill_linear_gradient(const vx_rect &r, vx_point start, vx_point end,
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
            return VX_ERROR_OUT_OF_MEMORY;
        }
        const float s = surface_.dpi_scale;
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props{};
        props.startPoint = D2D1_POINT_2F{start.x * s, start.y * s};
        props.endPoint = D2D1_POINT_2F{end.x * s, end.y * s};
        ComPtr<ID2D1LinearGradientBrush> brush;
        hr = dc_->CreateLinearGradientBrush(props, collection.Get(), brush.GetAddressOf());
        if (failed(hr)) {
            return VX_ERROR_OUT_OF_MEMORY;
        }
        dc_->FillRectangle(D2D1_RECT_F{r.x * s, r.y * s, (r.x + r.width) * s, (r.y + r.height) * s},
                           brush.Get());
        return VX_OK;
    }

    vx_result draw_shadow(const vx_rect &r, const vx_corner_radii &radii, float sigma,
                          vx_point offset, const vx_color &color) override {
        const float s = surface_.dpi_scale;
        const float sig = sigma * s;
        const vx_rect shape{r.x + offset.x, r.y + offset.y, r.width, r.height};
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
            return VX_OK;
        }
        ID2D1Bitmap1 *mask = shadow_mask(key, shape.width * s, shape.height * s, radii, s);
        if (mask == nullptr) {
            return VX_ERROR_OUT_OF_MEMORY;
        }
        shadow_effect_->SetInput(0, mask);
        shadow_effect_->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, std::min(sig, 250.0f));
        const D2D1_VECTOR_4F tint{color.r, color.g, color.b, color.a};
        shadow_effect_->SetValue(D2D1_SHADOW_PROP_COLOR, tint);
        const D2D1_POINT_2F at{ox, oy};
        dc_->DrawImage(shadow_effect_.Get(), &at, nullptr, D2D1_INTERPOLATION_MODE_LINEAR,
                       D2D1_COMPOSITE_MODE_SOURCE_OVER);
        shadow_effect_->SetInput(0, nullptr);
        return VX_OK;
    }

  private:
    UINT width() const { return static_cast<UINT>(std::max(surface_.pixel_width, 1)); }
    UINT height() const { return static_cast<UINT>(std::max(surface_.pixel_height, 1)); }

    // Physical geometry; radii are logical and scaled by `s`.
    vx_result fill_shape(ID2D1DeviceContext *dc, float x, float y, float w, float h,
                         const vx_corner_radii &radii, float s, ID2D1Brush *brush) {
        const float tl = radii.top_left * s;
        const float tr = radii.top_right * s;
        const float br = radii.bottom_right * s;
        const float bl = radii.bottom_left * s;
        const D2D1_RECT_F rect{x, y, x + w, y + h};
        if (tl <= 0.0f && tr <= 0.0f && br <= 0.0f && bl <= 0.0f) {
            dc->FillRectangle(rect, brush);
            return VX_OK;
        }
        if (tl == tr && tr == br && br == bl) {
            dc->FillRoundedRectangle(D2D1_ROUNDED_RECT{rect, tl, tl}, brush);
            return VX_OK;
        }
        ComPtr<ID2D1PathGeometry> path;
        if (failed(factory_->CreatePathGeometry(path.GetAddressOf()))) {
            return VX_ERROR_OUT_OF_MEMORY;
        }
        ComPtr<ID2D1GeometrySink> sink;
        if (failed(path->Open(sink.GetAddressOf()))) {
            return VX_ERROR_OUT_OF_MEMORY;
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
            return VX_ERROR_OUT_OF_MEMORY;
        }
        dc->FillGeometry(path.Get(), brush);
        return VX_OK;
    }

    ID2D1Bitmap1 *shadow_mask(const ShadowKey &key, float w, float h, const vx_corner_radii &radii,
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
        const vx_result r = fill_shape(aux_dc_.Get(), static_cast<float>(key.frac_x) * 0.25f,
                                       static_cast<float>(key.frac_y) * 0.25f, w, h, radii, s,
                                       aux_brush_.Get());
        hr = aux_dc_->EndDraw();
        aux_dc_->SetTarget(nullptr);
        if (r != VX_OK || failed(hr)) {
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
    void trim() override {
        if (!device_ready_ || drawing_) {
            return;
        }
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

  private:

    // Diagnostic switches (tools\mem_matrix.cmd): read once per device.
    static bool env_is(const char *name, const char *value) {
        char buffer[16] = {};
        const DWORD len = GetEnvironmentVariableA(name, buffer, sizeof(buffer));
        return len > 0 && len < sizeof(buffer) && std::strcmp(buffer, value) == 0;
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

    vx_result create_device() {
        release_device();
        // No driver worker threads: an idle window gains nothing from them,
        // and some drivers (Intel) reserve megabytes of command buffers per
        // thread.
        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT |
                     D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS;
        if (env_is("VEXEL_D3D_SINGLETHREADED", "1")) {
            flags |= D3D11_CREATE_DEVICE_SINGLETHREADED;
        }
        static const D3D_FEATURE_LEVEL all_levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                                       D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0,
                                                       D3D_FEATURE_LEVEL_9_3};
        // VEXEL_D3D_LEVEL=10 or 9 caps the feature level (Direct2D needs no
        // more than 10_0; 9 is the lowest it supports).
        size_t first_level = 0;
        if (env_is("VEXEL_D3D_LEVEL", "10")) {
            first_level = 2;
        } else if (env_is("VEXEL_D3D_LEVEL", "9")) {
            first_level = 4;
        }
        const D3D_FEATURE_LEVEL *levels = all_levels + first_level;
        const UINT level_count = static_cast<UINT>(sizeof(all_levels) / sizeof(all_levels[0]) - first_level);
        // VEXEL_D3D_DRIVER=warp forces the CPU rasterizer (diagnostics: tells
        // GPU driver memory apart from VexelUI's own).
        const bool force_warp = env_is("VEXEL_D3D_DRIVER", "warp");
        HRESULT hr = force_warp ? E_FAIL
                                : D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
                                                    level_count, D3D11_SDK_VERSION, d3d_.GetAddressOf(),
                                                    nullptr, nullptr);
        bool warp = false;
        if (failed(hr)) {
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, level_count,
                                   D3D11_SDK_VERSION, d3d_.GetAddressOf(), nullptr, nullptr);
            warp = true;
        }
        if (failed(hr)) {
            return VX_ERROR_UNSUPPORTED;
        }
        ComPtr<IDXGIDevice> dxgi_device;
        if (failed(d3d_.As(&dxgi_device))) {
            return VX_ERROR_PLATFORM;
        }
        ComPtr<IDXGIDevice1> dxgi_device1;
        if (SUCCEEDED(d3d_.As(&dxgi_device1))) {
            dxgi_device1->SetMaximumFrameLatency(1); // one queued frame, not three
        }
        if (failed(factory_->CreateDevice(dxgi_device.Get(), d2d_device_.GetAddressOf())) ||
            failed(d2d_device_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
                                                    dc_.GetAddressOf()))) {
            return VX_ERROR_PLATFORM;
        }
        dc_->SetDpi(96.0f, 96.0f);
        dc_->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
        if (failed(dc_->CreateSolidColorBrush(D2D1_COLOR_F{0.0f, 0.0f, 0.0f, 1.0f},
                                              brush_.GetAddressOf()))) {
            return VX_ERROR_PLATFORM;
        }

        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> dxgi_factory;
        if (failed(dxgi_device->GetAdapter(adapter.GetAddressOf())) ||
            failed(adapter->GetParent(__uuidof(IDXGIFactory2),
                                      reinterpret_cast<void **>(dxgi_factory.GetAddressOf())))) {
            return VX_ERROR_PLATFORM;
        }
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width();
        desc.Height = height();
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        if (transparent_) {
            desc.Scaling = DXGI_SCALING_STRETCH; // required for composition swap chains
            desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
            hr = dxgi_factory->CreateSwapChainForComposition(d3d_.Get(), &desc, nullptr,
                                                             swap_chain_.GetAddressOf());
            if (failed(hr)) {
                return VX_ERROR_PLATFORM;
            }
            // VEXEL_DCOMP_DEVICE=none: DirectComposition without its own
            // link to the D3D device (the swap chain is its only content).
            hr = DCompositionCreateDevice(env_is("VEXEL_DCOMP_DEVICE", "none") ? nullptr : dxgi_device.Get(),
                                          __uuidof(IDCompositionDevice),
                                          reinterpret_cast<void **>(dcomp_.GetAddressOf()));
            if (failed(hr) || failed(dcomp_->CreateTargetForHwnd(hwnd_, TRUE, dcomp_target_.GetAddressOf())) ||
                failed(dcomp_->CreateVisual(dcomp_visual_.GetAddressOf())) ||
                failed(dcomp_visual_->SetContent(swap_chain_.Get())) ||
                failed(dcomp_target_->SetRoot(dcomp_visual_.Get())) || failed(dcomp_->Commit())) {
                return VX_ERROR_PLATFORM;
            }
        } else {
            desc.Scaling = DXGI_SCALING_NONE; // no stretched frames while resizing
            desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
            hr = dxgi_factory->CreateSwapChainForHwnd(d3d_.Get(), hwnd_, &desc, nullptr, nullptr,
                                                      swap_chain_.GetAddressOf());
            if (failed(hr)) {
                return VX_ERROR_PLATFORM;
            }
        }
        dxgi_factory->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);
        std::snprintf(description_, sizeof(description_), "direct2d (%s%s)",
                      warp ? "warp" : "hardware", transparent_ ? ", composition" : "");
        const vx_result r = create_targets();
        if (r == VX_OK) {
            device_ready_ = true;
        }
        return r;
    }

    vx_result create_targets() {
        ComPtr<IDXGISurface> surface;
        if (failed(swap_chain_->GetBuffer(0, __uuidof(IDXGISurface),
                                          reinterpret_cast<void **>(surface.GetAddressOf())))) {
            return VX_ERROR_PLATFORM;
        }
        D2D1_BITMAP_PROPERTIES1 props{};
        props.pixelFormat = D2D1_PIXEL_FORMAT{
            DXGI_FORMAT_B8G8R8A8_UNORM,
            transparent_ ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE};
        props.dpiX = 96.0f;
        props.dpiY = 96.0f;
        props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
        if (failed(dc_->CreateBitmapFromDxgiSurface(surface.Get(), &props,
                                                    back_buffer_.GetAddressOf()))) {
            return VX_ERROR_PLATFORM;
        }
        props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
        props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
        if (failed(dc_->CreateBitmap(D2D1_SIZE_U{width(), height()}, nullptr, 0, &props,
                                     offscreen_.GetAddressOf()))) {
            return VX_ERROR_OUT_OF_MEMORY;
        }
        full_copy_pending_ = true;
        return VX_OK;
    }

    void release_device() {
        device_ready_ = false;
        drawing_ = false;
        clip_pushed_ = false;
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
    vx_result recover() {
        const vx_result r = create_device();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return r;
    }

    vx_surface_desc surface_;
    HWND hwnd_;
    bool transparent_;
    bool device_ready_ = false;
    bool drawing_ = false;
    bool clip_pushed_ = false;
    bool full_copy_pending_ = true;
    char description_[64] = "direct2d";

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
};

} // namespace

BackendResult create_d2d_backend(const vx_surface_desc &surface) {
    if (surface.kind != VX_SURFACE_WIN32) {
        return BackendResult{nullptr, VX_ERROR_UNSUPPORTED};
    }
    try {
        auto backend = std::make_unique<D2DBackend>(surface);
        const vx_result r = backend->init();
        if (r != VX_OK) {
            return BackendResult{nullptr, r};
        }
        return BackendResult{std::move(backend), VX_OK};
    } catch (const std::bad_alloc &) {
        return BackendResult{nullptr, VX_ERROR_OUT_OF_MEMORY};
    }
}

} // namespace vexel::render

#else // !_WIN32

namespace vexel::render {

BackendResult create_d2d_backend(const vx_surface_desc &surface) {
    (void)surface;
    return BackendResult{nullptr, VX_ERROR_UNSUPPORTED};
}

} // namespace vexel::render

#endif
