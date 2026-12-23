// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Comparison benchmark: the window with MiyovUI (Framework mode).

#include <miyov/miyov.h>

#include <cstdio>

namespace {

constexpr const char *kFolders[] = {"Inbox", "Today", "Projects", "Archive", "Settings"};
constexpr size_t kRows = 12;

size_t folder_text(size_t row, char *buffer, size_t size, void *) {
    return static_cast<size_t>(std::snprintf(buffer, size, "%s", kFolders[row]));
}

size_t row_text(size_t row, char *buffer, size_t size, void *) {
    return static_cast<size_t>(
        std::snprintf(buffer, size, "Row %zu: the same small window in every toolkit", row + 1));
}

mv_widget *add(mv_widget *parent, uint32_t kind, const char *text = nullptr) {
    mv_widget *widget = nullptr;
    if (mv_widget_create(parent, kind, &widget) == MV_OK && text != nullptr) {
        mv_widget_set_text(widget, text);
    }
    return widget;
}

template <typename Change> void layout(mv_widget *widget, Change change) {
    mv_layout_style style{};
    style.struct_size = sizeof(style);
    if (mv_widget_get_layout_style(widget, &style) == MV_OK) {
        change(style);
        mv_widget_set_layout_style(widget, &style);
    }
}

void fill(mv_layout_style &style) {
    style.flex_grow = 1.0F;
    style.align_self = MV_ALIGN_STRETCH;
    style.width = mv_dimension{0.0F, MV_UNIT_AUTO};
    style.height = mv_dimension{0.0F, MV_UNIT_AUTO};
}

} // namespace

int main() {
    mv_app_desc app_desc{};
    app_desc.struct_size = sizeof(app_desc);
    app_desc.name = "Compare";
    app_desc.chrome = MV_CHROME_WIN11;
    mv_app *app = nullptr;
    if (mv_app_create(&app_desc, &app) != MV_OK) {
        return 1;
    }
    mv_app_set_color_scheme(app, MV_COLOR_SCHEME_DARK);
    const mv_color accent{76.0F / 255.0F, 194.0F / 255.0F, 1.0F, 1.0F};
    mv_app_set_accent_color(app, &accent);
    mv_style *primary = nullptr;
    if (mv_style_create(app, "primary", nullptr, &primary) == MV_OK) {
        mv_style_set_color(primary, "control.background", accent);
        mv_style_set_color(primary, "text", mv_color{0.0F, 0.0F, 0.0F, 1.0F});
    }

    mv_ui_window_desc window_desc{};
    window_desc.struct_size = sizeof(window_desc);
    window_desc.title = "Compare";
    window_desc.width = 640;
    window_desc.height = 420;
    window_desc.flags = MV_WINDOW_RESIZABLE;
    window_desc.chrome = MV_CHROME_APP_DEFAULT;
    mv_ui_window *window = nullptr;
    if (mv_ui_window_create(app, &window_desc, &window) != MV_OK) {
        mv_app_destroy(app);
        return 1;
    }

    mv_widget *columns = add(mv_ui_window_root(window), MV_WIDGET_ROW);
    layout(columns, [](mv_layout_style &style) {
        fill(style);
        style.column_gap = 12.0F;
    });

    mv_widget *sidebar = add(columns, MV_WIDGET_COLUMN);
    layout(sidebar, [](mv_layout_style &style) {
        style.width = mv_dimension{160.0F, MV_UNIT_POINTS};
        style.align_self = MV_ALIGN_STRETCH;
        style.row_gap = 8.0F;
    });
    mv_widget *button = add(sidebar, MV_WIDGET_BUTTON, "New");
    mv_widget_set_style_name(button, "primary");
    layout(button, [](mv_layout_style &style) { style.align_self = MV_ALIGN_STRETCH; });
    mv_widget *folders = add(sidebar, MV_WIDGET_LIST_VIEW, "Folders");
    layout(folders, fill);
    mv_list_view_set_source(folders, sizeof(kFolders) / sizeof(kFolders[0]), folder_text, nullptr);
    mv_widget_set_value(folders, 0.0);

    mv_widget *content = add(columns, MV_WIDGET_COLUMN);
    layout(content, [](mv_layout_style &style) {
        fill(style);
        style.row_gap = 8.0F;
    });
    add(content, MV_WIDGET_LABEL, "Inbox");
    mv_widget *rows = add(content, MV_WIDGET_LIST_VIEW, "Rows");
    layout(rows, fill);
    mv_list_view_set_source(rows, kRows, row_text, nullptr);

    const int32_t code = mv_app_run(app);
    mv_app_destroy(app);
    return code;
}
