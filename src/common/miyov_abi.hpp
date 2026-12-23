// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Reading and writing the public structs that start with `struct_size`, for
// callers built against an older or a newer header.
//
// A caller sets struct_size to the sizeof it was compiled with. read()
// copies that many bytes into a zeroed struct of today's size, so fields
// the caller does not know are 0; write() stores only the bytes the caller
// has room for. Both refuse a struct smaller than it was in v0.1.
//
// Adding a field to a public struct after v0.1:
//   1. append it, starting at or after the old sizeof (never in the old
//      tail padding, whose bytes old callers leave unset), and make 0 mean
//      "as before";
//   2. leave its MIYOV_V01_STRUCT line below alone;
//   3. update its size in tests/abi_layout.inc (tests/test_abi.cpp).
//
// Header-only and built on the public C11 headers alone, so src/framework
// may include it.
#ifndef MIYOV_COMMON_ABI_HPP
#define MIYOV_COMMON_ABI_HPP

#include <miyov/miyov.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace miyov::abi {

// Bytes of T up to the end of its last v0.1 field.
template <typename T> struct V01Size;

#define MIYOV_V01_STRUCT(type, last_field)                                     \
    template <> struct V01Size<type> {                                         \
        static constexpr size_t value = offsetof(type, last_field) + sizeof(type::last_field); \
    }

MIYOV_V01_STRUCT(mv_surface_desc, flags);
MIYOV_V01_STRUCT(mv_image_view, dirty);
MIYOV_V01_STRUCT(mv_window_desc, owner);
MIYOV_V01_STRUCT(mv_drag_data, file_count);
MIYOV_V01_STRUCT(mv_event, data);
MIYOV_V01_STRUCT(mv_file_dialog_desc, filter_index);
MIYOV_V01_STRUCT(mv_message_box_desc, default_button);
MIYOV_V01_STRUCT(mv_tray_desc, userdata);
MIYOV_V01_STRUCT(mv_notification_desc, userdata);
MIYOV_V01_STRUCT(mv_appearance, reduced_motion);
MIYOV_V01_STRUCT(mv_print_job_desc, flags);
MIYOV_V01_STRUCT(mv_print_dialog_desc, initial);
MIYOV_V01_STRUCT(mv_canvas_desc, surface);
MIYOV_V01_STRUCT(mv_font_desc, italic);
MIYOV_V01_STRUCT(mv_text_layout_desc, line_spacing);
MIYOV_V01_STRUCT(mv_text_stats, glyphs_rasterized);
MIYOV_V01_STRUCT(mv_layout_style, grid_auto_rows);
MIYOV_V01_STRUCT(mv_a11y_text_run, word_count);
MIYOV_V01_STRUCT(mv_a11y_action_request, focus);
MIYOV_V01_STRUCT(mv_app_desc, theme);
MIYOV_V01_STRUCT(mv_ui_window_desc, chrome);
MIYOV_V01_STRUCT(mv_ui_frame_stats, last_damage);
MIYOV_V01_STRUCT(mv_drag_source_desc, userdata);
MIYOV_V01_STRUCT(mv_animation_desc, userdata);
MIYOV_V01_STRUCT(mv_app_stats, animation_frames);
MIYOV_V01_STRUCT(mv_ui_print_desc, margin_mm);
MIYOV_V01_STRUCT(mv_widget_class_vtable, class_destroy);
MIYOV_V01_STRUCT(mv_render_pass_vtable, destroy);
MIYOV_V01_STRUCT(mv_theme_vtable, destroy);

#undef MIYOV_V01_STRUCT

template <typename T> bool size_ok(const T *p) {
    static_assert(std::is_trivially_copyable_v<T>);
    return p != nullptr && p->struct_size >= V01Size<T>::value;
}

// Copies the caller's struct; false (out untouched) for NULL or a struct
// smaller than in v0.1.
template <typename T> bool read(const T *in, T &out) {
    if (!size_ok(in)) {
        return false;
    }
    T copy{};
    std::memcpy(&copy, in, std::min<size_t>(in->struct_size, sizeof(T)));
    copy.struct_size = static_cast<uint32_t>(sizeof(T));
    out = copy;
    return true;
}

// Fills the caller's struct as far as it goes; struct_size becomes the
// number of bytes that are valid.
template <typename T> bool write(T *out, T value) {
    if (!size_ok(out)) {
        return false;
    }
    const size_t n = std::min<size_t>(out->struct_size, sizeof(T));
    value.struct_size = static_cast<uint32_t>(n);
    std::memcpy(out, &value, n);
    return true;
}

} // namespace miyov::abi

#endif // MIYOV_COMMON_ABI_HPP
