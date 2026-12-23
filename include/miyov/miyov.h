/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The MiyovUI Authors
 *
 * miyov/miyov.h -- Master C11 ABI header for MiyovUI.
 *
 * Includes base.h (shared types, error codes, versioning), every Layer 1
 * module header (window, render, text, layout, a11y) and the Layer 2
 * framework (ui.h: mv_app_*, windows, widgets, signals), and declares the
 * public plugin extension hooks used by miyov-pro and third parties:
 *       mv_register_widget_class  (miyov-ui)
 *       mv_register_render_pass   (miyov-render)
 *       mv_register_theme         (miyov-ui)
 *
 * ABI stability: see base.h.
 *
 * Every vtable starts with `struct_size` and `abi_version` so the host can
 * reject plugins built against an incompatible ABI and so that new trailing
 * fields can be added in minor versions without breaking old plugins.
 */
#ifndef MIYOV_MIYOV_H
#define MIYOV_MIYOV_H

#include "miyov/base.h"
#include "miyov/window.h"
#include "miyov/desktop.h"
#include "miyov/print.h"
#include "miyov/render.h"
#include "miyov/text.h"
#include "miyov/layout.h"
#include "miyov/a11y.h"
#include "miyov/ui.h"
#include "miyov/i18n.h"

/* ========================================================================= */
/* Plugin hook: widget classes                                               */
/* ========================================================================= */

/* Instances are created with mv_widget_create_custom (ui.h). The class's
 * callbacks run on the UI thread. Logical window coordinates throughout. */

typedef struct mv_widget_class_vtable {
    uint32_t struct_size;   /* sizeof(mv_widget_class_vtable) */
    uint32_t abi_version;   /* MV_API_VERSION the plugin was built against */
    const char *class_name; /* unique, e.g. "pro.DataGrid"; copied by host */
    void *class_userdata;   /* passed to create() */

    /* Allocate per-instance state. Return NULL on failure. Required. */
    void *(*create)(void *class_userdata, mv_widget *widget);
    /* Free per-instance state. Required. */
    void (*destroy)(void *instance);
    /* Optional. Report desired size given the available space. */
    mv_result (*measure)(void *instance, mv_size available,
                         mv_size *out_desired);
    /* Optional. Accept final bounds after layout. */
    mv_result (*arrange)(void *instance, const mv_rect *bounds);
    /* Optional. Draw; `dirty` is the damaged region in logical pixels. */
    mv_result (*paint)(void *instance, mv_canvas *canvas, const mv_rect *dirty);
    /* Optional. Return true if the event was consumed. */
    bool (*handle_event)(void *instance, const mv_event *event);
    /* Optional. Populate the widget's accessibility node. */
    mv_result (*build_a11y)(void *instance, mv_a11y_node *node);
    /* Optional. Called once when the class is unregistered. */
    void (*class_destroy)(void *class_userdata);
} mv_widget_class_vtable;

/* ========================================================================= */
/* Plugin hook: render passes                                                */
/* ========================================================================= */

typedef uint32_t mv_render_pass_id;

typedef struct mv_render_pass_vtable {
    uint32_t struct_size; /* sizeof(mv_render_pass_vtable) */
    uint32_t abi_version; /* MV_API_VERSION the plugin was built against */
    const char *name;     /* unique, copied by host */
    int32_t order;        /* lower runs first; built-in content is order 0 */
    void *userdata;

    /* Required. Called from mv_canvas_end_frame() before present. */
    mv_result (*execute)(void *userdata, mv_canvas *canvas,
                         const mv_irect *damage);
    /* Optional. Called once on unregister. */
    void (*destroy)(void *userdata);
} mv_render_pass_vtable;

/* ========================================================================= */
/* Plugin hook: themes                                                       */
/* ========================================================================= */

/* Themes provide the tokens the chrome presets and widgets draw with (see
 * the token list in ui.h). miyov-ui registers its built-in themes through
 * this same hook. */
typedef uint32_t mv_theme_id;

enum mv_theme_value_kind {
    MV_THEME_VALUE_COLOR = 0,
    MV_THEME_VALUE_NUMBER = 1
};

typedef struct mv_theme_token {
    const char *name; /* e.g. "accent", "window.radius" */
    uint32_t kind;    /* enum mv_theme_value_kind */
    mv_color color;
    float number;
} mv_theme_token;

typedef struct mv_theme_vtable {
    uint32_t struct_size; /* sizeof(mv_theme_vtable) */
    uint32_t abi_version; /* MV_API_VERSION the plugin was built against */
    const char *name;     /* unique, copied by host */
    uint32_t chrome;      /* enum mv_chrome_preset this theme pairs with */
    const mv_theme_token *tokens; /* static tokens, copied by host */
    size_t token_count;
    void *userdata;

    /* Optional dynamic lookup, consulted before static tokens. */
    mv_result (*resolve_token)(void *userdata, const char *token_name,
                               mv_theme_token *out_token);
    /* Optional. Called once on unregister. */
    void (*destroy)(void *userdata);
} mv_theme_vtable;

/* ========================================================================= */
/* Plugin entry point                                                        */
/* ========================================================================= */

typedef struct mv_plugin_info {
    uint32_t struct_size; /* sizeof(mv_plugin_info) */
    uint32_t abi_version; /* MV_API_VERSION the plugin was built against */
    const char *name;
    const char *version;
} mv_plugin_info;

/*
 * A plugin shared library exports this symbol with C linkage. The host passes
 * its mv_api_version(); the plugin fills `out_info` and performs its
 * registrations through the hooks below. The host loads the library itself
 * (LoadLibrary, dlopen). Host and plugin must use the same shared MiyovUI
 * libraries: a plugin cannot reach a MiyovUI linked statically into the
 * program.
 */
#define MV_PLUGIN_ENTRY_SYMBOL "mv_plugin_entry"
typedef mv_result (*mv_plugin_entry_fn)(uint32_t host_api_version,
                                        mv_plugin_info *out_info);

MV_EXTERN_C_BEGIN

/* Widget classes (implemented by miyov-ui). */
MV_UI_API mv_result mv_register_widget_class(
    const mv_widget_class_vtable *vtable, mv_widget_class_id *out_id);
MV_UI_API mv_result mv_unregister_widget_class(mv_widget_class_id id);
MV_UI_API mv_result mv_find_widget_class(const char *class_name,
                                         mv_widget_class_id *out_id);
MV_UI_API size_t mv_widget_class_count(void);

/* Render passes (implemented by miyov-render; usable in library mode). */
MV_RENDER_API mv_result mv_register_render_pass(
    const mv_render_pass_vtable *vtable, mv_render_pass_id *out_id);
MV_RENDER_API mv_result mv_unregister_render_pass(mv_render_pass_id id);
MV_RENDER_API size_t mv_render_pass_count(void);

/* Themes (implemented by miyov-ui). */
MV_UI_API mv_result mv_register_theme(const mv_theme_vtable *vtable,
                                      mv_theme_id *out_id);
MV_UI_API mv_result mv_unregister_theme(mv_theme_id id);
MV_UI_API mv_result mv_find_theme(const char *theme_name, mv_theme_id *out_id);
/* MV_ERROR_NOT_FOUND if the theme or token is unknown. out_token->name
 * points at `token_name`. Dynamic resolve_token() wins over static tokens. */
MV_UI_API mv_result mv_theme_lookup(const char *theme_name,
                                    const char *token_name,
                                    mv_theme_token *out_token);
MV_UI_API size_t mv_theme_count(void);

MV_EXTERN_C_END

#endif /* MIYOV_MIYOV_H */
