// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Physical key translation to enum mv_key (USB HID keyboard usages).
//
// Linux evdev codes (Wayland wl_keyboard; X11 keycode - 8) and Win32 PS/2
// set-1 scancodes share the same numbering for the main block, so one table
// serves both. Win32 extended (E0-prefixed) keys map onto their evdev
// equivalents first.

#include "window_impl.hpp"

#include <array>

namespace miyov::window {
namespace {

// Index: evdev code (linux/input-event-codes.h). Value: enum mv_key.
constexpr std::array<uint8_t, 128> kEvdevToHid = [] {
    std::array<uint8_t, 128> t{};
    t[1] = MV_KEY_ESCAPE;
    const uint8_t digits[] = {MV_KEY_1, MV_KEY_2, MV_KEY_3, MV_KEY_4, MV_KEY_5,
                              MV_KEY_6, MV_KEY_7, MV_KEY_8, MV_KEY_9, MV_KEY_0};
    for (int i = 0; i < 10; ++i) {
        t[static_cast<size_t>(2 + i)] = digits[i];
    }
    t[12] = MV_KEY_MINUS;
    t[13] = MV_KEY_EQUAL;
    t[14] = MV_KEY_BACKSPACE;
    t[15] = MV_KEY_TAB;
    const uint8_t row1[] = {MV_KEY_Q, MV_KEY_W, MV_KEY_E, MV_KEY_R, MV_KEY_T,
                            MV_KEY_Y, MV_KEY_U, MV_KEY_I, MV_KEY_O, MV_KEY_P};
    for (int i = 0; i < 10; ++i) {
        t[static_cast<size_t>(16 + i)] = row1[i];
    }
    t[26] = MV_KEY_LEFT_BRACKET;
    t[27] = MV_KEY_RIGHT_BRACKET;
    t[28] = MV_KEY_ENTER;
    t[29] = MV_KEY_LEFT_CTRL;
    const uint8_t row2[] = {MV_KEY_A, MV_KEY_S, MV_KEY_D, MV_KEY_F, MV_KEY_G,
                            MV_KEY_H, MV_KEY_J, MV_KEY_K, MV_KEY_L};
    for (int i = 0; i < 9; ++i) {
        t[static_cast<size_t>(30 + i)] = row2[i];
    }
    t[39] = MV_KEY_SEMICOLON;
    t[40] = MV_KEY_APOSTROPHE;
    t[41] = MV_KEY_GRAVE;
    t[42] = MV_KEY_LEFT_SHIFT;
    t[43] = MV_KEY_BACKSLASH;
    const uint8_t row3[] = {MV_KEY_Z, MV_KEY_X, MV_KEY_C, MV_KEY_V, MV_KEY_B, MV_KEY_N, MV_KEY_M};
    for (int i = 0; i < 7; ++i) {
        t[static_cast<size_t>(44 + i)] = row3[i];
    }
    t[51] = MV_KEY_COMMA;
    t[52] = MV_KEY_PERIOD;
    t[53] = MV_KEY_SLASH;
    t[54] = MV_KEY_RIGHT_SHIFT;
    t[55] = MV_KEY_KP_MULTIPLY;
    t[56] = MV_KEY_LEFT_ALT;
    t[57] = MV_KEY_SPACE;
    t[58] = MV_KEY_CAPS_LOCK;
    for (int i = 0; i < 10; ++i) {
        t[static_cast<size_t>(59 + i)] = static_cast<uint8_t>(MV_KEY_F1 + i);
    }
    t[69] = MV_KEY_NUM_LOCK;
    t[70] = MV_KEY_SCROLL_LOCK;
    t[71] = MV_KEY_KP_7;
    t[72] = MV_KEY_KP_8;
    t[73] = MV_KEY_KP_9;
    t[74] = MV_KEY_KP_SUBTRACT;
    t[75] = MV_KEY_KP_4;
    t[76] = MV_KEY_KP_5;
    t[77] = MV_KEY_KP_6;
    t[78] = MV_KEY_KP_ADD;
    t[79] = MV_KEY_KP_1;
    t[80] = MV_KEY_KP_2;
    t[81] = MV_KEY_KP_3;
    t[82] = MV_KEY_KP_0;
    t[83] = MV_KEY_KP_DECIMAL;
    t[87] = MV_KEY_F11;
    t[88] = MV_KEY_F12;
    t[96] = MV_KEY_KP_ENTER;
    t[97] = MV_KEY_RIGHT_CTRL;
    t[98] = MV_KEY_KP_DIVIDE;
    t[99] = MV_KEY_PRINT_SCREEN;
    t[100] = MV_KEY_RIGHT_ALT;
    t[102] = MV_KEY_HOME;
    t[103] = MV_KEY_UP;
    t[104] = MV_KEY_PAGE_UP;
    t[105] = MV_KEY_LEFT;
    t[106] = MV_KEY_RIGHT;
    t[107] = MV_KEY_END;
    t[108] = MV_KEY_DOWN;
    t[109] = MV_KEY_PAGE_DOWN;
    t[110] = MV_KEY_INSERT;
    t[111] = MV_KEY_DELETE;
    t[119] = MV_KEY_PAUSE;
    t[125] = MV_KEY_LEFT_SUPER;
    t[126] = MV_KEY_RIGHT_SUPER;
    return t;
}();

} // namespace

uint32_t key_from_evdev(uint32_t evdev_code) {
    return evdev_code < kEvdevToHid.size() ? kEvdevToHid[evdev_code] : 0U;
}

uint32_t key_from_win32(uint32_t scancode, bool extended, uint32_t virtual_key) {
    // VK_PAUSE / VK_NUMLOCK share scancode 0x45 with inverted E0 flags.
    if (virtual_key == 0x13U) {
        return MV_KEY_PAUSE;
    }
    if (virtual_key == 0x90U) {
        return MV_KEY_NUM_LOCK;
    }
    if (extended) {
        switch (scancode) {
        case 0x1C: return MV_KEY_KP_ENTER;
        case 0x1D: return MV_KEY_RIGHT_CTRL;
        case 0x35: return MV_KEY_KP_DIVIDE;
        case 0x37: return MV_KEY_PRINT_SCREEN;
        case 0x38: return MV_KEY_RIGHT_ALT;
        case 0x47: return MV_KEY_HOME;
        case 0x48: return MV_KEY_UP;
        case 0x49: return MV_KEY_PAGE_UP;
        case 0x4B: return MV_KEY_LEFT;
        case 0x4D: return MV_KEY_RIGHT;
        case 0x4F: return MV_KEY_END;
        case 0x50: return MV_KEY_DOWN;
        case 0x51: return MV_KEY_PAGE_DOWN;
        case 0x52: return MV_KEY_INSERT;
        case 0x53: return MV_KEY_DELETE;
        case 0x5B: return MV_KEY_LEFT_SUPER;
        case 0x5C: return MV_KEY_RIGHT_SUPER;
        default: return MV_KEY_UNKNOWN;
        }
    }
    if (scancode == 0x54U) {
        return MV_KEY_PRINT_SCREEN; // Alt+PrintScreen (SysRq)
    }
    return key_from_evdev(scancode);
}

} // namespace miyov::window
