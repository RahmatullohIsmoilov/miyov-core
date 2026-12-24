// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Comparison benchmark: the window with Dear ImGui, on its Win32 and
// Direct3D 11 backends, set up like the example that comes with it.
//
// By default it draws all the time at the rate of the screen, as Dear ImGui
// programs do. With --on-demand it waits for input and draws only then,
// which is the best an idle Dear ImGui program can do.

#ifndef UNICODE
#define UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <d3d11.h>
#include <dwmapi.h>

#include <cwchar>
#include <memory>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND window, UINT message, WPARAM wparam, LPARAM lparam);

namespace {

struct Release {
    void operator()(IUnknown *object) const { object->Release(); }
};
template <typename T> using Com = std::unique_ptr<T, Release>;

struct State {
    Com<ID3D11Device> device;
    Com<ID3D11DeviceContext> context;
    Com<IDXGISwapChain> swap_chain;
    Com<ID3D11RenderTargetView> view;
    UINT width = 0;
    UINT height = 0;
};
State g;

void create_view() {
    ID3D11Texture2D *buffer = nullptr;
    if (FAILED(g.swap_chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&buffer)))) {
        return;
    }
    const Com<ID3D11Texture2D> owner(buffer);
    ID3D11RenderTargetView *view = nullptr;
    if (SUCCEEDED(g.device->CreateRenderTargetView(buffer, nullptr, &view))) {
        g.view.reset(view);
    }
}

bool create_device(HWND window) {
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 2;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = window;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    for (const D3D_DRIVER_TYPE driver : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        IDXGISwapChain *swap_chain = nullptr;
        ID3D11Device *device = nullptr;
        ID3D11DeviceContext *context = nullptr;
        if (SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, driver, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &desc,
                                                    &swap_chain, &device, nullptr, &context))) {
            g.swap_chain.reset(swap_chain);
            g.device.reset(device);
            g.context.reset(context);
            create_view();
            return true;
        }
    }
    return false;
}

LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (ImGui_ImplWin32_WndProcHandler(window, message, wparam, lparam) != 0) {
        return 1;
    }
    switch (message) {
    case WM_SIZE:
        g.width = LOWORD(lparam);
        g.height = HIWORD(lparam);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

void content(float scale) {
    static constexpr const char *kFolders[] = {"Inbox", "Today", "Projects", "Archive", "Settings"};
    static int selected = 0;
    const ImGuiViewport *viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    ImGui::Begin("Compare", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
    ImGui::BeginChild("Sidebar", ImVec2(160.0F * scale, 0.0F));
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0x4c, 0xc2, 0xff, 0xff));
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(0, 0, 0, 0xff));
    ImGui::Button("New", ImVec2(-1.0F, 28.0F * scale));
    ImGui::PopStyleColor(2);
    for (int i = 0; i < IM_ARRAYSIZE(kFolders); ++i) {
        if (ImGui::Selectable(kFolders[i], selected == i)) {
            selected = i;
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("Content");
    ImGui::TextUnformatted("Inbox");
    ImGui::BeginChild("Rows", ImVec2(0.0F, 0.0F), ImGuiChildFlags_Borders);
    for (int row = 1; row <= 12; ++row) {
        ImGui::Text("Row %d: the same small window in every toolkit", row);
    }
    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::End();
}

void draw(float scale) {
    static UINT width = 0;
    static UINT height = 0;
    if (g.width != 0 && g.height != 0 && (g.width != width || g.height != height)) {
        width = g.width;
        height = g.height;
        g.view.reset();
        g.swap_chain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH);
        create_view();
    }
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    content(scale);
    ImGui::Render();
    const float background[4] = {0.125F, 0.125F, 0.125F, 1.0F};
    ID3D11RenderTargetView *view = g.view.get();
    g.context->OMSetRenderTargets(1, &view, nullptr);
    g.context->ClearRenderTargetView(view, background);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    g.swap_chain->Present(1, 0);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, wchar_t *arguments, int show) {
    const bool on_demand = std::wcsstr(arguments, L"--on-demand") != nullptr;
    ImGui_ImplWin32_EnableDpiAwareness();
    WNDCLASSEXW type{};
    type.cbSize = sizeof(type);
    type.lpfnWndProc = procedure;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.lpszClassName = L"Compare";
    RegisterClassExW(&type);
    const auto dpi = static_cast<int>(GetDpiForSystem());
    const float scale = static_cast<float>(dpi) / 96.0F;
    HWND window = CreateWindowExW(0, type.lpszClassName, L"Compare", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                  MulDiv(640, dpi, 96), MulDiv(420, dpi, 96), nullptr, nullptr, instance, nullptr);
    if (window == nullptr || !create_device(window)) {
        return 1;
    }
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(window, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    ShowWindow(window, show);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::StyleColorsDark();
    ImGui::GetStyle().ScaleAllSizes(scale);
    ImGui::GetIO().Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 18.0F * scale);
    ImGui_ImplWin32_Init(window);
    ImGui_ImplDX11_Init(g.device.get(), g.context.get());

    // Dear ImGui needs a few frames until a change has settled.
    int frames_left = 3;
    bool running = true;
    while (running) {
        if (on_demand && frames_left == 0) {
            WaitMessage();
        }
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
            running = running && message.message != WM_QUIT;
            frames_left = 3;
        }
        if (running && (!on_demand || frames_left > 0)) {
            draw(scale);
            frames_left -= frames_left > 0 ? 1 : 0;
        }
    }
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    g = State{};
    return 0;
}
