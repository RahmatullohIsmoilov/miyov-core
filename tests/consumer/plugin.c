/* SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The MiyovUI Authors
 *
 * A plugin: registers one widget class with the host's MiyovUI. */
#include <miyov/miyov.h>

#if defined(_WIN32)
#define PLUGIN_EXPORT __declspec(dllexport)
#else
#define PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

PLUGIN_EXPORT mv_result plugin_register(void);

static int state;

static void *create(void *class_userdata, mv_widget *widget) {
    (void)class_userdata;
    (void)widget;
    return &state;
}

static void destroy(void *instance) { (void)instance; }

mv_result plugin_register(void) {
    mv_widget_class_vtable vt = {0};
    vt.struct_size = (uint32_t)sizeof(vt);
    vt.abi_version = MV_API_VERSION;
    vt.class_name = "consumer.Plugin";
    vt.create = create;
    vt.destroy = destroy;
    return mv_register_widget_class(&vt, NULL);
}
