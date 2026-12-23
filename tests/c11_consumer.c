/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The MiyovUI Authors
 *
 * A strict ISO C11 program that consumes the full public ABI and links every
 * module. Proves the boundary is usable from plain C (no C++ types leak).
 */
#include <miyov/miyov.h>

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
    mv_canvas *canvas;
    int frames;
} frame_state;

static bool on_event(const mv_event *ev, void *userdata) {
    frame_state *st = (frame_state *)userdata;
    if (ev->type == MV_EVENT_PAINT) {
        const mv_rect r = {0.0f, 0.0f, 8.0f, 8.0f};
        const mv_color red = {1.0f, 0.0f, 0.0f, 1.0f};
        CHECK(mv_canvas_begin_frame(st->canvas, &ev->data.paint.damage) == MV_OK);
        CHECK(mv_canvas_fill_rect(st->canvas, &r, red) == MV_OK);
        CHECK(mv_canvas_end_frame(st->canvas) == MV_OK);
        if (++st->frames >= 2) {
            mv_window_request_close(ev->window);
        } else {
            mv_window_invalidate_rect(ev->window, &r);
        }
    }
    return true;
}

static mv_result count_pass(void *userdata, mv_canvas *canvas,
                            const mv_irect *damage) {
    (void)canvas;
    (void)damage;
    ++*(int *)userdata;
    return MV_OK;
}

int main(void) {
    mv_window_desc wd;
    mv_window *win = NULL;
    mv_surface_desc surface;
    mv_canvas_desc cd;
    frame_state st;
    mv_render_pass_vtable pass;
    mv_render_pass_id pass_id = 0;
    int pass_runs = 0;
    const uint8_t *pixels = NULL;
    mv_layout_node *root = NULL;
    mv_layout_style style;
    mv_a11y_tree *tree = NULL;

    CHECK(mv_api_version() == MV_API_VERSION);
    CHECK(mv_api_version_compatible(MV_API_VERSION));
    CHECK(strcmp(mv_result_string(MV_ERROR_ABI_MISMATCH), "ABI version mismatch") == 0);
    printf("MiyovUI ABI %s\n", mv_api_version_string());

    CHECK(mv_render_prewarm(MV_RENDER_BACKEND_AUTO) == MV_OK);
    CHECK(mv_render_prewarm(99U) == MV_ERROR_INVALID_ARGUMENT);
    CHECK(mv_process_uptime_ms() < 3.6e9); /* -1 when unknown */
    memset(&wd, 0, sizeof wd);
    wd.struct_size = (uint32_t)sizeof wd;
    wd.title = "c11";
    wd.width = 32;
    wd.height = 32;
    wd.flags = MV_WINDOW_BORDERLESS;
    wd.chrome = MV_CHROME_MACOS;
    CHECK(mv_window_create(&wd, &win) == MV_OK);
    surface.struct_size = 4; /* too small to be a mv_surface_desc */
    CHECK(mv_window_get_surface(win, &surface) == MV_ERROR_INVALID_ARGUMENT);
    surface.struct_size = (uint32_t)sizeof surface;
    CHECK(mv_window_get_surface(win, &surface) == MV_OK);
    {
        /* Headless: no screen position, reported as such (zeroed). */
        mv_irect client;
        mv_irect frame;
        uint32_t move_type;
        size_t move_size;
        client.x = frame.x = 7;
        CHECK(mv_window_get_screen_bounds(win, &client, &frame) == MV_ERROR_UNSUPPORTED);
        CHECK(client.x == 0 && client.width == 0 && frame.x == 0 && frame.height == 0);
        CHECK(mv_window_get_screen_bounds(win, NULL, NULL) == MV_ERROR_UNSUPPORTED);
        move_type = MV_EVENT_MOVE; /* variables: MSVC C4127 rejects constant conditions */
        move_size = sizeof(mv_event_move);
        CHECK(move_type == 14 && move_size == 8);
    }

    memset(&cd, 0, sizeof cd);
    cd.struct_size = (uint32_t)sizeof cd;
    cd.backend = MV_RENDER_BACKEND_AUTO;
    cd.surface = &surface;
    st.canvas = NULL;
    st.frames = 0;
    CHECK(mv_canvas_create(&cd, &st.canvas) == MV_OK);

    memset(&pass, 0, sizeof pass);
    pass.struct_size = (uint32_t)sizeof pass;
    pass.abi_version = MV_API_VERSION;
    pass.name = "c11.counter";
    pass.userdata = &pass_runs;
    pass.execute = count_pass;
    CHECK(mv_register_render_pass(&pass, &pass_id) == MV_OK);

    CHECK(mv_window_set_event_callback(win, on_event, &st) == MV_OK);
    while (mv_wait_events(MV_WAIT_FOREVER)) {
        /* caller-owned loop */
    }
    CHECK(st.frames == 2);
    CHECK(pass_runs == 2);
    CHECK(mv_canvas_read_pixels(st.canvas, &pixels, NULL, NULL) == MV_OK);
    CHECK(pixels != NULL && pixels[0] == 255 && pixels[3] == 255);
    CHECK(mv_unregister_render_pass(pass_id) == MV_OK);
    mv_canvas_destroy(st.canvas);
    mv_window_destroy(win);

    CHECK(mv_layout_node_create(&root) == MV_OK);
    mv_layout_style_init(&style, sizeof(style));
    style.direction = MV_FLEX_COLUMN;
    CHECK(mv_layout_node_set_style(root, &style) == MV_OK);
    {
        const mv_size avail = {100.0f, 50.0f};
        mv_rect frame;
        CHECK(mv_layout_compute(root, avail) == MV_OK);
        CHECK(mv_layout_node_get_frame(root, &frame) == MV_OK && frame.width == 100.0f);
    }
    mv_layout_node_destroy(root);

    CHECK(mv_a11y_tree_create(&tree) == MV_OK);
    CHECK(mv_a11y_tree_node_count(tree) == 1U);
    mv_a11y_tree_destroy(tree);

    CHECK(mv_widget_class_count() == 0U);
    CHECK(mv_theme_count() == 0U);

    if (g_failures != 0) {
        fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    puts("all checks passed");
    return 0;
}
