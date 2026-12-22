// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Links miyov-ui: plugin hooks (widget classes, themes) and mv_app_run().

#include "mv_test.hpp"

#include <miyov/miyov.h>

#include <chrono>
#include <cstring>
#include <thread>

namespace {

struct Counters {
    int created = 0;
    int class_destroyed = 0;
};

void *widget_create(void *class_userdata, mv_widget *) {
    ++static_cast<Counters *>(class_userdata)->created;
    return class_userdata;
}
void widget_destroy(void *) {}
void widget_class_destroy(void *class_userdata) {
    ++static_cast<Counters *>(class_userdata)->class_destroyed;
}

void test_widget_classes() {
    Counters counters;
    mv_widget_class_vtable vt{};
    vt.struct_size = sizeof(vt);
    vt.abi_version = MV_API_VERSION;
    vt.class_name = "pro.DataGrid";
    vt.class_userdata = &counters;
    vt.create = widget_create;
    vt.destroy = widget_destroy;
    vt.class_destroy = widget_class_destroy;

    mv_widget_class_id id = 0;
    MV_CHECK_EQ(mv_register_widget_class(&vt, &id), MV_OK);
    MV_CHECK(id != 0U);
    MV_CHECK_EQ(mv_register_widget_class(&vt, nullptr), MV_ERROR_ALREADY_EXISTS);

    mv_widget_class_id found = 0;
    MV_CHECK_EQ(mv_find_widget_class("pro.DataGrid", &found), MV_OK);
    MV_CHECK_EQ(found, id);
    MV_CHECK_EQ(mv_find_widget_class("pro.Missing", &found), MV_ERROR_NOT_FOUND);

    mv_widget_class_vtable bad = vt;
    bad.class_name = "pro.Future";
    bad.abi_version = MV_MAKE_VERSION(MV_API_VERSION_MAJOR_VALUE,
                                      MV_API_VERSION_MINOR_VALUE + 1, 0);
    MV_CHECK_EQ(mv_register_widget_class(&bad, nullptr), MV_ERROR_ABI_MISMATCH);
    bad.abi_version = MV_API_VERSION;
    bad.struct_size = 8;
    MV_CHECK_EQ(mv_register_widget_class(&bad, nullptr), MV_ERROR_INVALID_ARGUMENT);

    MV_CHECK_EQ(mv_widget_class_count(), 1U);
    MV_CHECK_EQ(mv_unregister_widget_class(id), MV_OK);
    MV_CHECK_EQ(counters.class_destroyed, 1);
    MV_CHECK_EQ(mv_widget_class_count(), 0U);
}

mv_result resolve_accent(void *, const char *name, mv_theme_token *out) {
    if (std::strcmp(name, "accent") == 0) {
        out->kind = MV_THEME_VALUE_COLOR;
        out->color = mv_color{0.0f, 0.47f, 1.0f, 1.0f};
        return MV_OK;
    }
    return MV_ERROR_NOT_FOUND;
}

void test_themes() {
    const mv_theme_token tokens[] = {
        {"window.radius", MV_THEME_VALUE_NUMBER, mv_color{0, 0, 0, 0}, 8.0f},
        {"accent", MV_THEME_VALUE_COLOR, mv_color{1, 0, 0, 1}, 0.0f},
    };
    mv_theme_vtable vt{};
    vt.struct_size = sizeof(vt);
    vt.abi_version = MV_API_VERSION;
    vt.name = "pro.midnight";
    vt.chrome = MV_CHROME_MACOS;
    vt.tokens = tokens;
    vt.token_count = 2;
    vt.resolve_token = resolve_accent;

    mv_theme_id id = 0;
    MV_CHECK_EQ(mv_register_theme(&vt, &id), MV_OK);
    MV_CHECK_EQ(mv_register_theme(&vt, nullptr), MV_ERROR_ALREADY_EXISTS);

    mv_theme_token tok{};
    MV_CHECK_EQ(mv_theme_lookup("pro.midnight", "window.radius", &tok), MV_OK);
    MV_CHECK(tok.number == 8.0f);
    MV_CHECK_EQ(mv_theme_lookup("pro.midnight", "accent", &tok), MV_OK);
    MV_CHECK(tok.color.b == 1.0f); // dynamic resolver wins
    MV_CHECK_EQ(mv_theme_lookup("pro.midnight", "nope", &tok), MV_ERROR_NOT_FOUND);
    MV_CHECK_EQ(mv_theme_lookup("missing", "accent", &tok), MV_ERROR_NOT_FOUND);

    mv_app_desc ad{};
    ad.struct_size = sizeof(ad);
    ad.name = "theme-test";
    ad.chrome = MV_CHROME_MACOS;
    ad.theme = "pro.midnight";
    mv_app *app = nullptr;
    MV_CHECK_EQ(mv_app_create(&ad, &app), MV_OK);
    MV_CHECK(std::strcmp(mv_app_get_theme(app), "pro.midnight") == 0);
    MV_CHECK_EQ(mv_app_set_theme(app, "unknown"), MV_ERROR_NOT_FOUND);
    mv_app_destroy(app);

    // Creating an app registered the built-in themes through the same hook.
    const size_t with_builtins = mv_theme_count();
    MV_CHECK(with_builtins >= 7U);
    mv_theme_token builtin{};
    MV_CHECK_EQ(mv_theme_lookup("win11-light", "accent", &builtin), MV_OK);
    MV_CHECK_EQ(mv_unregister_theme(id), MV_OK);
    MV_CHECK_EQ(mv_theme_count(), with_builtins - 1U);
}

void test_app_run_quit() {
    mv_app_desc ad{};
    ad.struct_size = sizeof(ad);
    ad.name = "run-test";
    mv_app *app = nullptr;
    MV_CHECK_EQ(mv_app_create(&ad, &app), MV_OK);

    // No windows: run returns immediately.
    MV_CHECK_EQ(mv_app_run(app), 0);

    mv_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.width = 100;
    wd.height = 100;
    wd.chrome = MV_CHROME_LINUX;
    mv_window *w = nullptr;
    MV_CHECK_EQ(mv_window_create(&wd, &w), MV_OK);

    // Quit from another thread while run() is blocked waiting for events.
    std::thread quitter([app] {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        mv_app_quit(app, 7);
    });
    MV_CHECK_EQ(mv_app_run(app), 7);
    quitter.join();

    mv_window_destroy(w);
    mv_app_destroy(app);
}

} // namespace

int main() {
    test_widget_classes();
    test_themes();
    test_app_run_quit();
    MV_TEST_MAIN_END();
}
