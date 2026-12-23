/* SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The MiyovUI Authors
 *
 * Loads the plugin given as argv[1] and checks that the class it registers
 * is visible here: host and plugin share one MiyovUI. */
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

int main(int argc, char **argv) {
    register_fn plugin_register;
    mv_widget_class_id id = 0;
    if (argc != 2 || !mv_api_version_compatible(MV_API_VERSION)) {
        return 1;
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
