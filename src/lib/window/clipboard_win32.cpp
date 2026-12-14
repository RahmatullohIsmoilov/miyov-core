// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vx_clipboard_set_text / vx_clipboard_get_text on Windows: CF_UNICODETEXT
// through OpenClipboard(NULL). Kept apart from backend_win32.cpp on purpose:
// the window procedure and its message handling do not take part (no
// clipboard owner window, no delayed rendering), so the Win32 window code
// is unchanged by it.

#include "window_impl.hpp"

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstring>
#include <string>

namespace vexel::window {

namespace {

// Another process may hold the clipboard open for a moment.
bool open_clipboard() {
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (OpenClipboard(nullptr) != FALSE) {
            return true;
        }
        Sleep(5);
    }
    return false;
}

} // namespace

bool set_clipboard_win32(const std::string &utf8) {
    const int wide = utf8.empty() ? 0
                                  : MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                                                        nullptr, 0);
    if (!utf8.empty() && wide <= 0) {
        return false;
    }
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (static_cast<size_t>(wide) + 1U) * sizeof(wchar_t));
    if (memory == nullptr) {
        return false;
    }
    auto *text = static_cast<wchar_t *>(GlobalLock(memory));
    if (text == nullptr) {
        GlobalFree(memory);
        return false;
    }
    if (wide > 0) {
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), text, wide);
    }
    text[wide] = L'\0';
    GlobalUnlock(memory);
    if (!open_clipboard()) {
        GlobalFree(memory);
        return false;
    }
    EmptyClipboard();
    const bool ok = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
    CloseClipboard();
    if (!ok) {
        GlobalFree(memory); // still ours when SetClipboardData failed
    }
    return ok;
}

bool get_clipboard_win32(std::string &out_utf8) {
    out_utf8.clear();
    if (IsClipboardFormatAvailable(CF_UNICODETEXT) == FALSE || !open_clipboard()) {
        return false;
    }
    bool ok = false;
    if (HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto *text = static_cast<const wchar_t *>(GlobalLock(data))) {
            const size_t limit = GlobalSize(data) / sizeof(wchar_t);
            size_t length = 0;
            while (length < limit && text[length] != L'\0') {
                ++length;
            }
            out_utf8 = utf16_to_utf8(reinterpret_cast<const char16_t *>(text), length);
            GlobalUnlock(data);
            ok = true;
        }
    }
    CloseClipboard();
    return ok;
}

} // namespace vexel::window

#else

namespace vexel::window {

bool set_clipboard_win32(const std::string &utf8) {
    (void)utf8;
    return false;
}

bool get_clipboard_win32(std::string &out_utf8) {
    (void)out_utf8;
    return false;
}

} // namespace vexel::window

#endif
