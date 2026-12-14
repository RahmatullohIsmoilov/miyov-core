// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vx_window_get_screen_bounds on Windows: a read-only query of the HWND,
// computed on each call. Kept apart from backend_win32.cpp on purpose: the
// window procedure and its message handling do not call it, so the Win32
// window code is unchanged by it. No VX_EVENT_MOVE is sent on Windows (UI
// Automation computes screen positions itself and does not need one).

#include "window_impl.hpp"

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>

namespace vexel::window {

bool query_screen_bounds_win32(const vx_window &window, vx_irect &client, vx_irect &frame) {
    if (!window.native) {
        return false;
    }
    vx_surface_desc surface{};
    surface.struct_size = sizeof(surface);
    window.native->describe_surface(surface);
    if (surface.kind != VX_SURFACE_WIN32 || surface.native_window == nullptr) {
        return false;
    }
    HWND hwnd = static_cast<HWND>(surface.native_window);
    // Physical pixels whatever the calling thread's DPI awareness is (the
    // window itself runs per-monitor v2); restored before returning.
    const DPI_AWARENESS_CONTEXT previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    RECT rc{};
    POINT origin{0, 0};
    bool ok = GetClientRect(hwnd, &rc) != FALSE && ClientToScreen(hwnd, &origin) != FALSE;
    if (ok) {
        client = vx_irect{static_cast<int32_t>(origin.x), static_cast<int32_t>(origin.y),
                          static_cast<int32_t>(rc.right - rc.left), static_cast<int32_t>(rc.bottom - rc.top)};
        frame = client;
        if ((window.flags & VX_WINDOW_BORDERLESS) == 0U) {
            // The visible frame (DWM), without the invisible resize borders
            // that GetWindowRect includes on Windows 10 and 11.
            constexpr DWORD kDwmaExtendedFrameBounds = 9; // DWMWA_EXTENDED_FRAME_BOUNDS
            RECT fr{};
            if (DwmGetWindowAttribute(hwnd, kDwmaExtendedFrameBounds, &fr, sizeof(fr)) == S_OK ||
                GetWindowRect(hwnd, &fr) != FALSE) {
                frame = vx_irect{static_cast<int32_t>(fr.left), static_cast<int32_t>(fr.top),
                                 static_cast<int32_t>(fr.right - fr.left), static_cast<int32_t>(fr.bottom - fr.top)};
            }
        }
    }
    if (previous != nullptr) {
        SetThreadDpiAwarenessContext(previous);
    }
    return ok;
}

} // namespace vexel::window

#else

namespace vexel::window {

bool query_screen_bounds_win32(const vx_window &window, vx_irect &client, vx_irect &frame) {
    (void)window;
    (void)client;
    (void)frame;
    return false;
}

} // namespace vexel::window

#endif
