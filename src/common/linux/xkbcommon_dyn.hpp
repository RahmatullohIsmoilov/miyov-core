// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// libxkbcommon, opened at run time.

#ifndef MIYOV_COMMON_LINUX_XKBCOMMON_DYN_HPP
#define MIYOV_COMMON_LINUX_XKBCOMMON_DYN_HPP

#include <xkbcommon/xkbcommon-compose.h>
#include <xkbcommon/xkbcommon.h>

#include "dyn_library.hpp"

#define MV_XKB_FUNCTIONS(X) \
    X(xkb_compose_state_feed) \
    X(xkb_compose_state_get_status) \
    X(xkb_compose_state_get_utf8) \
    X(xkb_compose_state_new) \
    X(xkb_compose_state_reset) \
    X(xkb_compose_state_unref) \
    X(xkb_compose_table_new_from_locale) \
    X(xkb_compose_table_unref) \
    X(xkb_context_new) \
    X(xkb_context_unref) \
    X(xkb_keymap_key_repeats) \
    X(xkb_keymap_new_from_buffer) \
    X(xkb_keymap_unref) \
    X(xkb_state_key_get_one_sym) \
    X(xkb_state_key_get_utf8) \
    X(xkb_state_new) \
    X(xkb_state_unref) \
    X(xkb_state_update_mask)

namespace miyov::dyn {
MV_DYN_LIBRARY(XkbLibrary, "libxkbcommon.so.0", MV_XKB_FUNCTIONS);
inline XkbLibrary xkbcommon;
} // namespace miyov::dyn

#define xkb_compose_state_feed (::miyov::dyn::xkbcommon.xkb_compose_state_feed)
#define xkb_compose_state_get_status (::miyov::dyn::xkbcommon.xkb_compose_state_get_status)
#define xkb_compose_state_get_utf8 (::miyov::dyn::xkbcommon.xkb_compose_state_get_utf8)
#define xkb_compose_state_new (::miyov::dyn::xkbcommon.xkb_compose_state_new)
#define xkb_compose_state_reset (::miyov::dyn::xkbcommon.xkb_compose_state_reset)
#define xkb_compose_state_unref (::miyov::dyn::xkbcommon.xkb_compose_state_unref)
#define xkb_compose_table_new_from_locale (::miyov::dyn::xkbcommon.xkb_compose_table_new_from_locale)
#define xkb_compose_table_unref (::miyov::dyn::xkbcommon.xkb_compose_table_unref)
#define xkb_context_new (::miyov::dyn::xkbcommon.xkb_context_new)
#define xkb_context_unref (::miyov::dyn::xkbcommon.xkb_context_unref)
#define xkb_keymap_key_repeats (::miyov::dyn::xkbcommon.xkb_keymap_key_repeats)
#define xkb_keymap_new_from_buffer (::miyov::dyn::xkbcommon.xkb_keymap_new_from_buffer)
#define xkb_keymap_unref (::miyov::dyn::xkbcommon.xkb_keymap_unref)
#define xkb_state_key_get_one_sym (::miyov::dyn::xkbcommon.xkb_state_key_get_one_sym)
#define xkb_state_key_get_utf8 (::miyov::dyn::xkbcommon.xkb_state_key_get_utf8)
#define xkb_state_new (::miyov::dyn::xkbcommon.xkb_state_new)
#define xkb_state_unref (::miyov::dyn::xkbcommon.xkb_state_unref)
#define xkb_state_update_mask (::miyov::dyn::xkbcommon.xkb_state_update_mask)

#endif // MIYOV_COMMON_LINUX_XKBCOMMON_DYN_HPP
