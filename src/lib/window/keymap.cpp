// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Physical key translation to enum vx_key (USB HID keyboard usages).
//
// Linux evdev codes (Wayland wl_keyboard; X11 keycode - 8) and Win32 PS/2
// set-1 scancodes share the same numbering for the main block, so one table
// serves both. Win32 extended (E0-prefixed) keys map onto their evdev
// equivalents first.

#include "window_impl.hpp"

#include <array>

namespace vexel::window {
namespace {

// Index: evdev code (linux/input-event-codes.h). Value: enum vx_key.
constexpr std::array<uint8_t, 128> kEvdevToHid = [] {
    std::array<uint8_t, 128> t{};
    t[1] = VX_KEY_ESCAPE;
    const uint8_t digits[] = {VX_KEY_1, VX_KEY_2, VX_KEY_3, VX_KEY_4, VX_KEY_5,
                              VX_KEY_6, VX_KEY_7, VX_KEY_8, VX_KEY_9, VX_KEY_0};
    for (int i = 0; i < 10; ++i) {
        t[static_cast<size_t>(2 + i)] = digits[i];
    }
    t[12] = VX_KEY_MINUS;
    t[13] = VX_KEY_EQUAL;
    t[14] = VX_KEY_BACKSPACE;
    t[15] = VX_KEY_TAB;
    const uint8_t row1[] = {VX_KEY_Q, VX_KEY_W, VX_KEY_E, VX_KEY_R, VX_KEY_T,
                            VX_KEY_Y, VX_KEY_U, VX_KEY_I, VX_KEY_O, VX_KEY_P};
    for (int i = 0; i < 10; ++i) {
        t[static_cast<size_t>(16 + i)] = row1[i];
    }
    t[26] = VX_KEY_LEFT_BRACKET;
    t[27] = VX_KEY_RIGHT_BRACKET;
    t[28] = VX_KEY_ENTER;
    t[29] = VX_KEY_LEFT_CTRL;
    const uint8_t row2[] = {VX_KEY_A, VX_KEY_S, VX_KEY_D, VX_KEY_F, VX_KEY_G,
                            VX_KEY_H, VX_KEY_J, VX_KEY_K, VX_KEY_L};
    for (int i = 0; i < 9; ++i) {
        t[static_cast<size_t>(30 + i)] = row2[i];
    }
    t[39] = VX_KEY_SEMICOLON;
    t[40] = VX_KEY_APOSTROPHE;
    t[41] = VX_KEY_GRAVE;
    t[42] = VX_KEY_LEFT_SHIFT;
    t[43] = VX_KEY_BACKSLASH;
    const uint8_t row3[] = {VX_KEY_Z, VX_KEY_X, VX_KEY_C, VX_KEY_V, VX_KEY_B, VX_KEY_N, VX_KEY_M};
    for (int i = 0; i < 7; ++i) {
        t[static_cast<size_t>(44 + i)] = row3[i];
    }
    t[51] = VX_KEY_COMMA;
    t[52] = VX_KEY_PERIOD;
    t[53] = VX_KEY_SLASH;
    t[54] = VX_KEY_RIGHT_SHIFT;
    t[55] = VX_KEY_KP_MULTIPLY;
    t[56] = VX_KEY_LEFT_ALT;
    t[57] = VX_KEY_SPACE;
    t[58] = VX_KEY_CAPS_LOCK;
    for (int i = 0; i < 10; ++i) {
        t[static_cast<size_t>(59 + i)] = static_cast<uint8_t>(VX_KEY_F1 + i);
    }
    t[69] = VX_KEY_NUM_LOCK;
    t[70] = VX_KEY_SCROLL_LOCK;
    t[71] = VX_KEY_KP_7;
    t[72] = VX_KEY_KP_8;
    t[73] = VX_KEY_KP_9;
    t[74] = VX_KEY_KP_SUBTRACT;
    t[75] = VX_KEY_KP_4;
    t[76] = VX_KEY_KP_5;
    t[77] = VX_KEY_KP_6;
    t[78] = VX_KEY_KP_ADD;
    t[79] = VX_KEY_KP_1;
    t[80] = VX_KEY_KP_2;
    t[81] = VX_KEY_KP_3;
    t[82] = VX_KEY_KP_0;
    t[83] = VX_KEY_KP_DECIMAL;
    t[87] = VX_KEY_F11;
    t[88] = VX_KEY_F12;
    t[96] = VX_KEY_KP_ENTER;
    t[97] = VX_KEY_RIGHT_CTRL;
    t[98] = VX_KEY_KP_DIVIDE;
    t[99] = VX_KEY_PRINT_SCREEN;
    t[100] = VX_KEY_RIGHT_ALT;
    t[102] = VX_KEY_HOME;
    t[103] = VX_KEY_UP;
    t[104] = VX_KEY_PAGE_UP;
    t[105] = VX_KEY_LEFT;
    t[106] = VX_KEY_RIGHT;
    t[107] = VX_KEY_END;
    t[108] = VX_KEY_DOWN;
    t[109] = VX_KEY_PAGE_DOWN;
    t[110] = VX_KEY_INSERT;
    t[111] = VX_KEY_DELETE;
    t[119] = VX_KEY_PAUSE;
    t[125] = VX_KEY_LEFT_SUPER;
    t[126] = VX_KEY_RIGHT_SUPER;
    return t;
}();

} // namespace

uint32_t key_from_evdev(uint32_t evdev_code) {
    return evdev_code < kEvdevToHid.size() ? kEvdevToHid[evdev_code] : 0U;
}

uint32_t key_from_win32(uint32_t scancode, bool extended, uint32_t virtual_key) {
    // VK_PAUSE / VK_NUMLOCK share scancode 0x45 with inverted E0 flags.
    if (virtual_key == 0x13U) {
        return VX_KEY_PAUSE;
    }
    if (virtual_key == 0x90U) {
        return VX_KEY_NUM_LOCK;
    }
    if (extended) {
        switch (scancode) {
        case 0x1C: return VX_KEY_KP_ENTER;
        case 0x1D: return VX_KEY_RIGHT_CTRL;
        case 0x35: return VX_KEY_KP_DIVIDE;
        case 0x37: return VX_KEY_PRINT_SCREEN;
        case 0x38: return VX_KEY_RIGHT_ALT;
        case 0x47: return VX_KEY_HOME;
        case 0x48: return VX_KEY_UP;
        case 0x49: return VX_KEY_PAGE_UP;
        case 0x4B: return VX_KEY_LEFT;
        case 0x4D: return VX_KEY_RIGHT;
        case 0x4F: return VX_KEY_END;
        case 0x50: return VX_KEY_DOWN;
        case 0x51: return VX_KEY_PAGE_DOWN;
        case 0x52: return VX_KEY_INSERT;
        case 0x53: return VX_KEY_DELETE;
        case 0x5B: return VX_KEY_LEFT_SUPER;
        case 0x5C: return VX_KEY_RIGHT_SUPER;
        default: return VX_KEY_UNKNOWN;
        }
    }
    if (scancode == 0x54U) {
        return VX_KEY_PRINT_SCREEN; // Alt+PrintScreen (SysRq)
    }
    return key_from_evdev(scancode);
}

} // namespace vexel::window
