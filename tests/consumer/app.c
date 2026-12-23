/* SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The MiyovUI Authors
 *
 * Opens a window and paints it once. With a plugin as argv[1] (shared
 * libraries): loads it and checks that the class it registers is visible
 * here, so host and plugin share one MiyovUI. */
#include <miyov/miyov.h>

#include <stdio.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

typedef mv_result (*register_fn)(void);

static register_fn load(const char *path) {
    /* C11 has no cast from an object pointer to a function pointer. */
    union {
        void *object;
        register_fn function;
    } symbol = {NULL};
#if defined(_WIN32)
    HMODULE module = LoadLibraryA(path);
    if (module != NULL) {
        symbol.function = (register_fn)GetProcAddress(module, "plugin_register");
    }
#else
    void *module = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (module != NULL) {
        symbol.object = dlsym(module, "plugin_register");
    } else {
        fprintf(stderr, "%s\n", dlerror());
    }
#endif
    return symbol.function;
}

/* Uses every module, so a library missing from the package shows here. */
static int open_window(void) {
    mv_app_desc app_desc = {.struct_size = sizeof(mv_app_desc), .name = "consumer"};
    mv_ui_window_desc window_desc = {.struct_size = sizeof(mv_ui_window_desc), .title = "Consumer",
                                     .width = 320, .height = 200};
    mv_app *app = NULL;
    mv_ui_window *window = NULL;
    int32_t code = -1;
    int turn;
    if (mv_app_create(&app_desc, &app) != MV_OK || mv_ui_window_create(app, &window_desc, &window) != MV_OK) {
        mv_app_destroy(app);
        return 0;
    }
    for (turn = 0; turn < 3; ++turn) {
        mv_app_step(app, 0, &code);
    }
    mv_app_quit(app, 7);
    code = mv_app_run(app);
    mv_app_destroy(app);
    return code == 7;
}

int main(int argc, char **argv) {
    register_fn plugin_register;
    mv_widget_class_id id = 0;
    if (!mv_api_version_compatible(MV_API_VERSION)) {
        return 1;
    }
    if (!open_window()) {
        fputs("the window did not open\n", stderr);
        return 4;
    }
    if (argc < 2) {
        puts("installed package: ok");
        return 0;
    }
    plugin_register = load(argv[1]);
    if (plugin_register == NULL || plugin_register() != MV_OK) {
        fputs("the plugin did not load\n", stderr);
        return 2;
    }
    if (mv_find_widget_class("consumer.Plugin", &id) != MV_OK || id == 0U) {
        fputs("the plugin registered with another copy of MiyovUI\n", stderr);
        return 3;
    }
    puts("installed package and plugin: ok");
    return 0;
}
