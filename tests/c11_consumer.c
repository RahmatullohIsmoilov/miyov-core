/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The VexelUI Authors
 *
 * A strict ISO C11 program that consumes the full public ABI and links every
 * module. Proves the boundary is usable from plain C (no C++ types leak).
 */
#include <vexel/vexel.h>

#include <stdio.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,   \
                    #cond);                                                    \
            ++g_failures;                                                      \
        }                                                                      \
    } while (0)

typedef struct frame_state {
    vx_canvas *canvas;
    int frames;
} frame_state;

static bool on_event(const vx_event *ev, void *userdata) {
    frame_state *st = (frame_state *)userdata;
    if (ev->type == VX_EVENT_PAINT) {
        const vx_rect r = {0.0f, 0.0f, 8.0f, 8.0f};
        const vx_color red = {1.0f, 0.0f, 0.0f, 1.0f};
        CHECK(vx_canvas_begin_frame(st->canvas, &ev->data.paint.damage) == VX_OK);
        CHECK(vx_canvas_fill_rect(st->canvas, &r, red) == VX_OK);
        CHECK(vx_canvas_end_frame(st->canvas) == VX_OK);
        if (++st->frames >= 2) {
            vx_window_request_close(ev->window);
        } else {
            vx_window_invalidate_rect(ev->window, &r);
        }
    }
    return true;
}

static vx_result count_pass(void *userdata, vx_canvas *canvas,
                            const vx_irect *damage) {
    (void)canvas;
    (void)damage;
    ++*(int *)userdata;
    return VX_OK;
}

int main(void) {
    vx_window_desc wd;
    vx_window *win = NULL;
    vx_surface_desc surface;
    vx_canvas_desc cd;
    frame_state st;
    vx_render_pass_vtable pass;
    vx_render_pass_id pass_id = 0;
    int pass_runs = 0;
    const uint8_t *pixels = NULL;
    vx_layout_node *root = NULL;
    vx_layout_style style;
    vx_a11y_tree *tree = NULL;

    CHECK(vx_api_version() == VX_API_VERSION);
    CHECK(vx_api_version_compatible(VX_API_VERSION));
    CHECK(strcmp(vx_result_string(VX_ERROR_ABI_MISMATCH), "ABI version mismatch") == 0);
    printf("VexelUI ABI %s\n", vx_api_version_string());

    CHECK(vx_render_prewarm(VX_RENDER_BACKEND_AUTO) == VX_OK);
    CHECK(vx_render_prewarm(99U) == VX_ERROR_INVALID_ARGUMENT);
    CHECK(vx_process_uptime_ms() < 3.6e9); /* -1 when unknown */
    memset(&wd, 0, sizeof wd);
    wd.struct_size = (uint32_t)sizeof wd;
    wd.title = "c11";
    wd.width = 32;
    wd.height = 32;
    wd.flags = VX_WINDOW_BORDERLESS;
    wd.chrome = VX_CHROME_MACOS;
    CHECK(vx_window_create(&wd, &win) == VX_OK);
    CHECK(vx_window_get_surface(win, &surface) == VX_OK);
    {
        /* Headless: no screen position, reported as such (zeroed). */
        vx_irect client;
        vx_irect frame;
        uint32_t move_type;
        size_t move_size;
        client.x = frame.x = 7;
        CHECK(vx_window_get_screen_bounds(win, &client, &frame) == VX_ERROR_UNSUPPORTED);
        CHECK(client.x == 0 && client.width == 0 && frame.x == 0 && frame.height == 0);
        CHECK(vx_window_get_screen_bounds(win, NULL, NULL) == VX_ERROR_UNSUPPORTED);
        move_type = VX_EVENT_MOVE; /* variables: MSVC C4127 rejects constant conditions */
        move_size = sizeof(vx_event_move);
        CHECK(move_type == 14 && move_size == 8);
    }

    memset(&cd, 0, sizeof cd);
    cd.struct_size = (uint32_t)sizeof cd;
    cd.backend = VX_RENDER_BACKEND_AUTO;
    cd.surface = surface;
    st.canvas = NULL;
    st.frames = 0;
    CHECK(vx_canvas_create(&cd, &st.canvas) == VX_OK);

    memset(&pass, 0, sizeof pass);
    pass.struct_size = (uint32_t)sizeof pass;
    pass.abi_version = VX_API_VERSION;
    pass.name = "c11.counter";
    pass.userdata = &pass_runs;
    pass.execute = count_pass;
    CHECK(vx_register_render_pass(&pass, &pass_id) == VX_OK);

    CHECK(vx_window_set_event_callback(win, on_event, &st) == VX_OK);
    while (vx_wait_events(VX_WAIT_FOREVER)) {
        /* caller-owned loop */
    }
    CHECK(st.frames == 2);
    CHECK(pass_runs == 2);
    CHECK(vx_canvas_read_pixels(st.canvas, &pixels, NULL, NULL) == VX_OK);
    CHECK(pixels != NULL && pixels[0] == 255 && pixels[3] == 255);
    CHECK(vx_unregister_render_pass(pass_id) == VX_OK);
    vx_canvas_destroy(st.canvas);
    vx_window_destroy(win);

    CHECK(vx_layout_node_create(&root) == VX_OK);
    vx_layout_style_init(&style);
    style.direction = VX_FLEX_COLUMN;
    CHECK(vx_layout_node_set_style(root, &style) == VX_OK);
    {
        const vx_size avail = {100.0f, 50.0f};
        vx_rect frame;
        CHECK(vx_layout_compute(root, avail) == VX_OK);
        CHECK(vx_layout_node_get_frame(root, &frame) == VX_OK && frame.width == 100.0f);
    }
    vx_layout_node_destroy(root);

    CHECK(vx_a11y_tree_create(&tree) == VX_OK);
    CHECK(vx_a11y_tree_node_count(tree) == 1U);
    vx_a11y_tree_destroy(tree);

    CHECK(vx_widget_class_count() == 0U);
    CHECK(vx_theme_count() == 0U);

    if (g_failures != 0) {
        fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    puts("all checks passed");
    return 0;
}
