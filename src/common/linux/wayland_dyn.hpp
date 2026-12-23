// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// libwayland-client, opened at run time. Include this instead of
// <wayland-client.h> and before the generated protocol headers, whose inline
// functions call through it too. The protocol descriptions (wl_*_interface)
// are compiled in from wayland.xml.

#ifndef MIYOV_COMMON_LINUX_WAYLAND_DYN_HPP
#define MIYOV_COMMON_LINUX_WAYLAND_DYN_HPP

#include <wayland-client-core.h>

#include "dyn_library.hpp"

#define MV_WAYLAND_FUNCTIONS(X) \
    X(wl_display_connect) \
    X(wl_display_disconnect) \
    X(wl_display_get_fd) \
    X(wl_display_flush) \
    X(wl_display_roundtrip) \
    X(wl_display_roundtrip_queue) \
    X(wl_display_dispatch_pending) \
    X(wl_display_dispatch_queue_pending) \
    X(wl_display_prepare_read) \
    X(wl_display_read_events) \
    X(wl_display_cancel_read) \
    X(wl_display_create_queue) \
    X(wl_event_queue_destroy) \
    X(wl_proxy_add_listener) \
    X(wl_proxy_create_wrapper) \
    X(wl_proxy_destroy) \
    X(wl_proxy_get_version) \
    X(wl_proxy_get_user_data) \
    X(wl_proxy_marshal_flags) \
    X(wl_proxy_set_queue) \
    X(wl_proxy_set_user_data) \
    X(wl_proxy_wrapper_destroy)

namespace miyov::dyn {
MV_DYN_LIBRARY(WaylandLibrary, "libwayland-client.so.0", MV_WAYLAND_FUNCTIONS);
inline WaylandLibrary wayland;
} // namespace miyov::dyn

#define wl_display_connect (::miyov::dyn::wayland.wl_display_connect)
#define wl_display_disconnect (::miyov::dyn::wayland.wl_display_disconnect)
#define wl_display_get_fd (::miyov::dyn::wayland.wl_display_get_fd)
#define wl_display_flush (::miyov::dyn::wayland.wl_display_flush)
#define wl_display_roundtrip (::miyov::dyn::wayland.wl_display_roundtrip)
#define wl_display_roundtrip_queue (::miyov::dyn::wayland.wl_display_roundtrip_queue)
#define wl_display_dispatch_pending (::miyov::dyn::wayland.wl_display_dispatch_pending)
#define wl_display_dispatch_queue_pending (::miyov::dyn::wayland.wl_display_dispatch_queue_pending)
#define wl_display_prepare_read (::miyov::dyn::wayland.wl_display_prepare_read)
#define wl_display_read_events (::miyov::dyn::wayland.wl_display_read_events)
#define wl_display_cancel_read (::miyov::dyn::wayland.wl_display_cancel_read)
#define wl_display_create_queue (::miyov::dyn::wayland.wl_display_create_queue)
#define wl_event_queue_destroy (::miyov::dyn::wayland.wl_event_queue_destroy)
#define wl_proxy_add_listener (::miyov::dyn::wayland.wl_proxy_add_listener)
#define wl_proxy_create_wrapper (::miyov::dyn::wayland.wl_proxy_create_wrapper)
#define wl_proxy_destroy (::miyov::dyn::wayland.wl_proxy_destroy)
#define wl_proxy_get_version (::miyov::dyn::wayland.wl_proxy_get_version)
#define wl_proxy_get_user_data (::miyov::dyn::wayland.wl_proxy_get_user_data)
#define wl_proxy_marshal_flags (::miyov::dyn::wayland.wl_proxy_marshal_flags)
#define wl_proxy_set_queue (::miyov::dyn::wayland.wl_proxy_set_queue)
#define wl_proxy_set_user_data (::miyov::dyn::wayland.wl_proxy_set_user_data)
#define wl_proxy_wrapper_destroy (::miyov::dyn::wayland.wl_proxy_wrapper_destroy)

#include <wayland-client-protocol.h>

#endif // MIYOV_COMMON_LINUX_WAYLAND_DYN_HPP
