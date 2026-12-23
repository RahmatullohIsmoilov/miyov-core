// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// The part of libXrandr that tells a monitor's refresh rate, opened at run
// time. Declared here instead of including <X11/extensions/Xrandr.h>, so
// building needs no further package: these structures are part of the
// library's ABI (libXrandr.so.2) and unchanged since RandR 1.2 (2007).

#ifndef MIYOV_COMMON_LINUX_XRANDR_DYN_HPP
#define MIYOV_COMMON_LINUX_XRANDR_DYN_HPP

#include <X11/Xlib.h>

#include "dyn_library.hpp"

namespace miyov::dyn::xrandr {

struct ModeInfo {
    XID id;
    unsigned int width;
    unsigned int height;
    unsigned long dot_clock;
    unsigned int h_sync_start;
    unsigned int h_sync_end;
    unsigned int h_total;
    unsigned int h_skew;
    unsigned int v_sync_start;
    unsigned int v_sync_end;
    unsigned int v_total;
    char *name;
    unsigned int name_length;
    unsigned long mode_flags;
};
constexpr unsigned long kInterlace = 0x10;
constexpr unsigned long kDoubleScan = 0x20;

struct ScreenResources {
    Time timestamp;
    Time config_timestamp;
    int ncrtc;
    XID *crtcs;
    int noutput;
    XID *outputs;
    int nmode;
    ModeInfo *modes;
};

struct CrtcInfo {
    Time timestamp;
    int x;
    int y;
    unsigned int width;
    unsigned int height;
    XID mode;
    unsigned short rotation;
    int noutput;
    XID *outputs;
    unsigned short rotations;
    int npossible;
    XID *possible;
};

struct Library {
    Bool (*query_extension)(Display *, int *event_base, int *error_base) = nullptr;
    Status (*query_version)(Display *, int *major, int *minor) = nullptr;
    ScreenResources *(*get_resources)(Display *, Window) = nullptr;
    void (*free_resources)(ScreenResources *) = nullptr;
    CrtcInfo *(*get_crtc)(Display *, ScreenResources *, XID crtc) = nullptr;
    void (*free_crtc)(CrtcInfo *) = nullptr;

    bool load() {
        static const bool loaded = open_library();
        return loaded;
    }

  private:
    bool open_library() {
        void *lib = dlopen("libXrandr.so.2", RTLD_NOW | RTLD_LOCAL);
        return lib != nullptr && symbol(lib, "XRRQueryExtension", query_extension) &&
               symbol(lib, "XRRQueryVersion", query_version) &&
               symbol(lib, "XRRGetScreenResourcesCurrent", get_resources) &&
               symbol(lib, "XRRFreeScreenResources", free_resources) &&
               symbol(lib, "XRRGetCrtcInfo", get_crtc) && symbol(lib, "XRRFreeCrtcInfo", free_crtc);
    }
};
inline Library library;

} // namespace miyov::dyn::xrandr

#endif // MIYOV_COMMON_LINUX_XRANDR_DYN_HPP
