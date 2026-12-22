// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// A pointer for scripted Wayland tests: a wlr virtual pointer (sway,
// wlroots) that stays plugged in while the tool runs, driven by lines on
// stdin, each answered with "ok" or "error ..." on stdout:
//
//   move <x> <y>             absolute, in layout pixels of an output of
//                            <width> x <height> (see the arguments)
//   click <left|right|middle>
//   quit
//
//   vpointer_wayland <width> <height>
//
// Command-line tools such as wlrctl create a device per command, and
// clients never see a click from a device that is gone before they read it.

#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

#include <wayland-client.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

namespace {

constexpr uint32_t kBtnLeft = 0x110;
constexpr uint32_t kBtnRight = 0x111;
constexpr uint32_t kBtnMiddle = 0x112;

uint32_t now_ms() {
    return static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

class Pointer {
  public:
    Pointer() = default;
    Pointer(const Pointer &) = delete;
    Pointer &operator=(const Pointer &) = delete;
    ~Pointer() {
        if (pointer_ != nullptr) {
            zwlr_virtual_pointer_v1_destroy(pointer_);
        }
        if (manager_ != nullptr) {
            zwlr_virtual_pointer_manager_v1_destroy(manager_);
        }
        if (seat_ != nullptr) {
            wl_seat_destroy(seat_);
        }
        if (registry_ != nullptr) {
            wl_registry_destroy(registry_);
        }
        if (display_ != nullptr) {
            wl_display_disconnect(display_);
        }
    }

    bool open() {
        display_ = wl_display_connect(nullptr);
        if (display_ == nullptr) {
            return false;
        }
        registry_ = wl_display_get_registry(display_);
        static const wl_registry_listener listener = {
            .global =
                [](void *data, wl_registry *r, uint32_t name, const char *iface, uint32_t) {
                    auto *self = static_cast<Pointer *>(data);
                    if (std::strcmp(iface, zwlr_virtual_pointer_manager_v1_interface.name) == 0) {
                        self->manager_ = static_cast<zwlr_virtual_pointer_manager_v1 *>(
                            wl_registry_bind(r, name, &zwlr_virtual_pointer_manager_v1_interface, 1));
                    } else if (std::strcmp(iface, wl_seat_interface.name) == 0 && self->seat_ == nullptr) {
                        self->seat_ = static_cast<wl_seat *>(wl_registry_bind(r, name, &wl_seat_interface, 1));
                    }
                },
            .global_remove = [](void *, wl_registry *, uint32_t) {},
        };
        wl_registry_add_listener(registry_, &listener, this);
        wl_display_roundtrip(display_);
        if (manager_ == nullptr) {
            return false;
        }
        pointer_ = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(manager_, seat_);
        wl_display_roundtrip(display_);
        return pointer_ != nullptr;
    }

    void move(uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
        zwlr_virtual_pointer_v1_motion_absolute(pointer_, now_ms(), x, y, width, height);
        zwlr_virtual_pointer_v1_frame(pointer_);
        wl_display_roundtrip(display_);
    }

    void click(uint32_t button) {
        for (const bool down : {true, false}) {
            zwlr_virtual_pointer_v1_button(pointer_, now_ms(), button,
                                           down ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED);
            zwlr_virtual_pointer_v1_frame(pointer_);
            wl_display_roundtrip(display_);
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
        }
    }

  private:
    wl_display *display_ = nullptr;
    wl_registry *registry_ = nullptr;
    wl_seat *seat_ = nullptr;
    zwlr_virtual_pointer_manager_v1 *manager_ = nullptr;
    zwlr_virtual_pointer_v1 *pointer_ = nullptr;
};

} // namespace

int main(int argc, char **argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: vpointer_wayland <output width> <output height>\n");
        return 2;
    }
    const long width = std::strtol(argv[1], nullptr, 10);
    const long height = std::strtol(argv[2], nullptr, 10);
    if (width <= 0 || height <= 0) {
        std::fprintf(stderr, "vpointer_wayland: bad output size\n");
        return 2;
    }
    Pointer pointer;
    if (!pointer.open()) {
        std::printf("error no wlr virtual pointer (zwlr_virtual_pointer_manager_v1)\n");
        return 77;
    }
    std::printf("ok\n");
    std::fflush(stdout);
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream in(line);
        std::string cmd;
        in >> cmd;
        if (cmd == "quit") {
            std::printf("ok\n");
            break;
        }
        if (cmd == "move") {
            long x = -1;
            long y = -1;
            in >> x >> y;
            if (x < 0 || y < 0 || x >= width || y >= height) {
                std::printf("error position out of the output\n");
            } else {
                pointer.move(static_cast<uint32_t>(x), static_cast<uint32_t>(y), static_cast<uint32_t>(width),
                             static_cast<uint32_t>(height));
                std::printf("ok\n");
            }
        } else if (cmd == "click") {
            std::string which;
            in >> which;
            const uint32_t button = which == "right" ? kBtnRight : which == "middle" ? kBtnMiddle : kBtnLeft;
            pointer.click(button);
            std::printf("ok\n");
        } else {
            std::printf("error unknown command\n");
        }
        std::fflush(stdout);
    }
    return 0;
}
