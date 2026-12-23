// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Comparison benchmark: the window with plain Win32, Direct2D and
// DirectWrite. The baseline: as little as a drawn window can be, without
// keyboard focus, screen reader support, scrolling or animations.

#ifndef UNICODE
#define UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>

#include <cwchar>
#include <memory>

namespace {

struct Release {
    void operator()(IUnknown *object) const { object->Release(); }
};
template <typename T> using Com = std::unique_ptr<T, Release>;

constexpr const wchar_t *kFolders[] = {L"Inbox", L"Today", L"Projects", L"Archive", L"Settings"};
constexpr int kRows = 12;

struct State {
    Com<ID2D1Factory> d2d;
    Com<IDWriteFactory> dwrite;
    Com<IDWriteTextFormat> format;
    Com<ID2D1HwndRenderTarget> target;
    Com<ID2D1SolidColorBrush> brush;
};
State g;

bool create_target(HWND window) {
    if (g.target) {
        return true;
    }
    RECT area{};
    GetClientRect(window, &area);
    const auto dpi = static_cast<float>(GetDpiForWindow(window));
    ID2D1HwndRenderTarget *target = nullptr;
    if (FAILED(g.d2d->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), dpi, dpi),
            D2D1::HwndRenderTargetProperties(window, D2D1::SizeU(static_cast<UINT32>(area.right),
                                                                 static_cast<UINT32>(area.bottom))),
            &target))) {
        return false;
    }
    g.target.reset(target);
    ID2D1SolidColorBrush *brush = nullptr;
    if (FAILED(target->CreateSolidColorBrush(D2D1::ColorF(0xffffff), &brush))) {
        g.target.reset();
        return false;
    }
    g.brush.reset(brush);
    return true;
}

void text(const wchar_t *string, float x, float y, float width, UINT32 color) {
    g.brush->SetColor(D2D1::ColorF(color));
    g.target->DrawText(string, static_cast<UINT32>(std::wcslen(string)), g.format.get(),
                       D2D1::RectF(x, y, x + width, y + 28.0F), g.brush.get());
}

void box(float x, float y, float width, float height, UINT32 color) {
    g.brush->SetColor(D2D1::ColorF(color));
    g.target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + width, y + height), 4.0F, 4.0F),
                                   g.brush.get());
}

void paint(HWND window) {
    if (!create_target(window)) {
        return;
    }
    const D2D1_SIZE_F size = g.target->GetSize();
    g.target->BeginDraw();
    g.target->Clear(D2D1::ColorF(0x202020));
    box(12.0F, 12.0F, 160.0F, 28.0F, 0x4cc2ff);
    text(L"New", 24.0F, 12.0F, 140.0F, 0x000000);
    box(12.0F, 48.0F, 160.0F, size.height - 60.0F, 0x2b2b2b);
    box(16.0F, 52.0F, 152.0F, 28.0F, 0x3d3d3d);
    float y = 52.0F;
    for (const wchar_t *folder : kFolders) {
        text(folder, 24.0F, y, 140.0F, 0xffffff);
        y += 28.0F;
    }
    text(L"Inbox", 184.0F, 12.0F, 300.0F, 0xffffff);
    box(184.0F, 48.0F, size.width - 196.0F, size.height - 60.0F, 0x2b2b2b);
    y = 52.0F;
    for (int row = 1; row <= kRows; ++row) {
        wchar_t line[64];
        std::swprintf(line, 64, L"Row %d: the same small window in every toolkit", row);
        text(line, 196.0F, y, size.width - 220.0F, 0xffffff);
        y += 28.0F;
    }
    if (g.target->EndDraw() == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
        g.brush.reset();
        g.target.reset();
        InvalidateRect(window, nullptr, FALSE);
    }
}

LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_PAINT:
        paint(window);
        ValidateRect(window, nullptr);
        return 0;
    case WM_SIZE:
        if (g.target) {
            g.target->Resize(D2D1::SizeU(LOWORD(lparam), HIWORD(lparam)));
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    case WM_DPICHANGED: {
        const RECT *area = reinterpret_cast<const RECT *>(lparam);
        SetWindowPos(window, nullptr, area->left, area->top, area->right - area->left, area->bottom - area->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        if (g.target) {
            g.target->SetDpi(LOWORD(wparam), LOWORD(wparam));
        }
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, wchar_t *, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ID2D1Factory *d2d = nullptr;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr,
                                 reinterpret_cast<void **>(&d2d)))) {
        return 1;
    }
    g.d2d.reset(d2d);
    IUnknown *dwrite = nullptr;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &dwrite))) {
        return 1;
    }
    g.dwrite.reset(static_cast<IDWriteFactory *>(dwrite));
    IDWriteTextFormat *format = nullptr;
    if (FAILED(g.dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                          DWRITE_FONT_STRETCH_NORMAL, 14.0F, L"en-us", &format))) {
        return 1;
    }
    g.format.reset(format);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    WNDCLASSEXW type{};
    type.cbSize = sizeof(type);
    type.lpfnWndProc = procedure;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.lpszClassName = L"Compare";
    RegisterClassExW(&type);
    const auto dpi = static_cast<int>(GetDpiForSystem());
    HWND window = CreateWindowExW(0, type.lpszClassName, L"Compare", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                  MulDiv(640, dpi, 96), MulDiv(420, dpi, 96), nullptr, nullptr, instance, nullptr);
    if (window == nullptr) {
        return 1;
    }
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(window, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    ShowWindow(window, show);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    g = State{};
    return 0;
}
