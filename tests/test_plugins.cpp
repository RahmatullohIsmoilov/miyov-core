// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Links vexel-ui: plugin hooks (widget classes, themes) and vx_app_run().

#include "vx_test.hpp"

#include <vexel/vexel.h>

#include <chrono>
#include <cstring>
#include <thread>

namespace {

struct Counters {
    int created = 0;
    int class_destroyed = 0;
};

void *widget_create(void *class_userdata, vx_widget *) {
    ++static_cast<Counters *>(class_userdata)->created;
    return class_userdata;
}
void widget_destroy(void *) {}
void widget_class_destroy(void *class_userdata) {
    ++static_cast<Counters *>(class_userdata)->class_destroyed;
}

void test_widget_classes() {
    Counters counters;
    vx_widget_class_vtable vt{};
    vt.struct_size = sizeof(vt);
    vt.abi_version = VX_API_VERSION;
    vt.class_name = "pro.DataGrid";
    vt.class_userdata = &counters;
    vt.create = widget_create;
    vt.destroy = widget_destroy;
    vt.class_destroy = widget_class_destroy;

    vx_widget_class_id id = 0;
    VX_CHECK_EQ(vx_register_widget_class(&vt, &id), VX_OK);
    VX_CHECK(id != 0U);
    VX_CHECK_EQ(vx_register_widget_class(&vt, nullptr), VX_ERROR_ALREADY_EXISTS);

    vx_widget_class_id found = 0;
    VX_CHECK_EQ(vx_find_widget_class("pro.DataGrid", &found), VX_OK);
    VX_CHECK_EQ(found, id);
    VX_CHECK_EQ(vx_find_widget_class("pro.Missing", &found), VX_ERROR_NOT_FOUND);

    vx_widget_class_vtable bad = vt;
    bad.class_name = "pro.Future";
    bad.abi_version = VX_MAKE_VERSION(VX_API_VERSION_MAJOR_VALUE,
                                      VX_API_VERSION_MINOR_VALUE + 1, 0);
    VX_CHECK_EQ(vx_register_widget_class(&bad, nullptr), VX_ERROR_ABI_MISMATCH);
    bad.abi_version = VX_API_VERSION;
    bad.struct_size = 8;
    VX_CHECK_EQ(vx_register_widget_class(&bad, nullptr), VX_ERROR_INVALID_ARGUMENT);

    VX_CHECK_EQ(vx_widget_class_count(), 1U);
    VX_CHECK_EQ(vx_unregister_widget_class(id), VX_OK);
    VX_CHECK_EQ(counters.class_destroyed, 1);
    VX_CHECK_EQ(vx_widget_class_count(), 0U);
}

vx_result resolve_accent(void *, const char *name, vx_theme_token *out) {
    if (std::strcmp(name, "accent") == 0) {
        out->kind = VX_THEME_VALUE_COLOR;
        out->color = vx_color{0.0f, 0.47f, 1.0f, 1.0f};
        return VX_OK;
    }
    return VX_ERROR_NOT_FOUND;
}

void test_themes() {
    const vx_theme_token tokens[] = {
        {"window.radius", VX_THEME_VALUE_NUMBER, vx_color{0, 0, 0, 0}, 8.0f},
        {"accent", VX_THEME_VALUE_COLOR, vx_color{1, 0, 0, 1}, 0.0f},
    };
    vx_theme_vtable vt{};
    vt.struct_size = sizeof(vt);
    vt.abi_version = VX_API_VERSION;
    vt.name = "pro.midnight";
    vt.chrome = VX_CHROME_MACOS;
    vt.tokens = tokens;
    vt.token_count = 2;
    vt.resolve_token = resolve_accent;

    vx_theme_id id = 0;
    VX_CHECK_EQ(vx_register_theme(&vt, &id), VX_OK);
    VX_CHECK_EQ(vx_register_theme(&vt, nullptr), VX_ERROR_ALREADY_EXISTS);

    vx_theme_token tok{};
    VX_CHECK_EQ(vx_theme_lookup("pro.midnight", "window.radius", &tok), VX_OK);
    VX_CHECK(tok.number == 8.0f);
    VX_CHECK_EQ(vx_theme_lookup("pro.midnight", "accent", &tok), VX_OK);
    VX_CHECK(tok.color.b == 1.0f); // dynamic resolver wins
    VX_CHECK_EQ(vx_theme_lookup("pro.midnight", "nope", &tok), VX_ERROR_NOT_FOUND);
    VX_CHECK_EQ(vx_theme_lookup("missing", "accent", &tok), VX_ERROR_NOT_FOUND);

    vx_app_desc ad{};
    ad.struct_size = sizeof(ad);
    ad.name = "theme-test";
    ad.chrome = VX_CHROME_MACOS;
    ad.theme = "pro.midnight";
    vx_app *app = nullptr;
    VX_CHECK_EQ(vx_app_create(&ad, &app), VX_OK);
    VX_CHECK(std::strcmp(vx_app_get_theme(app), "pro.midnight") == 0);
    VX_CHECK_EQ(vx_app_set_theme(app, "unknown"), VX_ERROR_NOT_FOUND);
    vx_app_destroy(app);

    // Creating an app registered the built-in themes through the same hook.
    const size_t with_builtins = vx_theme_count();
    VX_CHECK(with_builtins >= 7U);
    vx_theme_token builtin{};
    VX_CHECK_EQ(vx_theme_lookup("win11-light", "accent", &builtin), VX_OK);
    VX_CHECK_EQ(vx_unregister_theme(id), VX_OK);
    VX_CHECK_EQ(vx_theme_count(), with_builtins - 1U);
}

void test_app_run_quit() {
    vx_app_desc ad{};
    ad.struct_size = sizeof(ad);
    ad.name = "run-test";
    vx_app *app = nullptr;
    VX_CHECK_EQ(vx_app_create(&ad, &app), VX_OK);

    // No windows: run returns immediately.
    VX_CHECK_EQ(vx_app_run(app), 0);

    vx_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.width = 100;
    wd.height = 100;
    wd.chrome = VX_CHROME_LINUX;
    vx_window *w = nullptr;
    VX_CHECK_EQ(vx_window_create(&wd, &w), VX_OK);

    // Quit from another thread while run() is blocked waiting for events.
    std::thread quitter([app] {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        vx_app_quit(app, 7);
    });
    VX_CHECK_EQ(vx_app_run(app), 7);
    quitter.join();

    vx_window_destroy(w);
    vx_app_destroy(app);
}

} // namespace

int main() {
    test_widget_classes();
    test_themes();
    test_app_run_quit();
    VX_TEST_MAIN_END();
}
