// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// mv_layout_style fields set from a Python dict: miyov/_style.py turns a
// LayoutStyle into {C field name: value}. Numbers and enums are plain
// numbers, dimensions (value, enum mv_dimension_unit), edges (left, top,
// right, bottom), grid tracks ((min, unit), (max, unit)).
#ifndef MIYOV_PY_LAYOUT_STYLE_HPP
#define MIYOV_PY_LAYOUT_STYLE_HPP

#include <nanobind/nanobind.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/tuple.h>

#include <miyov/layout.h>

#include <cstdint>
#include <string>
#include <tuple>
#include <utility>

namespace miyov_py {

inline mv_grid_track to_track(nanobind::handle h) {
    using Size = std::pair<float, uint32_t>;
    const auto t = nanobind::cast<std::pair<Size, Size>>(h);
    return mv_grid_track{mv_track_size{t.first.first, t.first.second}, mv_track_size{t.second.first, t.second.second}};
}

inline void update_layout_style(mv_layout_style &s, const nanobind::dict &fields) {
    namespace nb = nanobind;
    struct Number {
        const char *name;
        float mv_layout_style::*member;
    };
    struct Unsigned {
        const char *name;
        uint32_t mv_layout_style::*member;
    };
    struct Signed {
        const char *name;
        int32_t mv_layout_style::*member;
    };
    struct Dimension {
        const char *name;
        mv_dimension mv_layout_style::*member;
    };
    struct Edges {
        const char *name;
        mv_edges mv_layout_style::*member;
    };
    struct Track {
        const char *name;
        mv_grid_track mv_layout_style::*member;
    };
    static constexpr Number numbers[] = {
        {"aspect_ratio", &mv_layout_style::aspect_ratio}, {"flex_grow", &mv_layout_style::flex_grow},
        {"flex_shrink", &mv_layout_style::flex_shrink},   {"row_gap", &mv_layout_style::row_gap},
        {"column_gap", &mv_layout_style::column_gap},
    };
    static constexpr Unsigned unsigneds[] = {
        {"display", &mv_layout_style::display},
        {"position", &mv_layout_style::position},
        {"direction", &mv_layout_style::direction},
        {"wrap", &mv_layout_style::wrap},
        {"justify_content", &mv_layout_style::justify_content},
        {"align_items", &mv_layout_style::align_items},
        {"align_self", &mv_layout_style::align_self},
        {"align_content", &mv_layout_style::align_content},
        {"justify_items", &mv_layout_style::justify_items},
        {"justify_self", &mv_layout_style::justify_self},
        {"margin_auto", &mv_layout_style::margin_auto},
        {"grid_column_span", &mv_layout_style::grid_column_span},
        {"grid_row_span", &mv_layout_style::grid_row_span},
        {"grid_auto_flow", &mv_layout_style::grid_auto_flow},
    };
    static constexpr Signed signeds[] = {
        {"grid_column_start", &mv_layout_style::grid_column_start},
        {"grid_row_start", &mv_layout_style::grid_row_start},
    };
    static constexpr Dimension dimensions[] = {
        {"width", &mv_layout_style::width},           {"height", &mv_layout_style::height},
        {"min_width", &mv_layout_style::min_width},   {"min_height", &mv_layout_style::min_height},
        {"max_width", &mv_layout_style::max_width},   {"max_height", &mv_layout_style::max_height},
        {"flex_basis", &mv_layout_style::flex_basis}, {"inset_left", &mv_layout_style::inset_left},
        {"inset_top", &mv_layout_style::inset_top},   {"inset_right", &mv_layout_style::inset_right},
        {"inset_bottom", &mv_layout_style::inset_bottom},
    };
    static constexpr Edges edges[] = {
        {"padding", &mv_layout_style::padding},
        {"border", &mv_layout_style::border},
        {"margin", &mv_layout_style::margin},
    };
    static constexpr Track tracks[] = {
        {"grid_auto_columns", &mv_layout_style::grid_auto_columns},
        {"grid_auto_rows", &mv_layout_style::grid_auto_rows},
    };
    for (auto [key, value] : fields) {
        const std::string name = nb::cast<std::string>(key);
        bool found = false;
        const auto set = [&](const auto &table, auto &&convert) {
            for (const auto &f : table) {
                if (!found && name == f.name) {
                    s.*(f.member) = convert(value);
                    found = true;
                }
            }
        };
        set(numbers, [](nb::handle v) { return nb::cast<float>(v); });
        set(unsigneds, [](nb::handle v) { return nb::cast<uint32_t>(v); });
        set(signeds, [](nb::handle v) { return nb::cast<int32_t>(v); });
        set(dimensions, [](nb::handle v) {
            const auto d = nb::cast<std::pair<float, uint32_t>>(v);
            return mv_dimension{d.first, d.second};
        });
        set(edges, [](nb::handle v) {
            const auto e = nb::cast<std::tuple<float, float, float, float>>(v);
            return mv_edges{std::get<0>(e), std::get<1>(e), std::get<2>(e), std::get<3>(e)};
        });
        set(tracks, [](nb::handle v) { return to_track(v); });
        if (!found) {
            throw nb::key_error(name.c_str());
        }
    }
}

} // namespace miyov_py

#endif // MIYOV_PY_LAYOUT_STYLE_HPP
