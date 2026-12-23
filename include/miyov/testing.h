/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The MiyovUI Authors
 *
 * miyov/testing.h -- hooks for automated tests: act as the desktop would.
 *
 * NOT part of the stable ABI. These functions can change or go away in any
 * release, so miyov/miyov.h does not include this header: include it in
 * tests, not in code you ship.
 */
#ifndef MIYOV_TESTING_H
#define MIYOV_TESTING_H

#include "miyov/miyov.h"

MV_EXTERN_C_BEGIN

/*
 * Tests and automation: act as the tray host would. `type` ACTIVATE or
 * SECONDARY clicks the icon; MENU_ITEM chooses `item_id` from its menu (it
 * must exist and be enabled). On Linux this goes through the real D-Bus
 * objects (StatusNotifierItem.Activate, com.canonical.dbusmenu Event), on
 * Windows through the icon's real window messages.
 */
MV_WINDOW_API mv_result mv_tray_simulate(mv_tray *tray, uint32_t type, uint32_t item_id);

/*
 * Tests and automation: deliver a drag event to `window` as if the OS had
 * sent it, on any backend. `type` is MV_EVENT_DRAG_ENTER, DRAG_OVER,
 * DRAG_LEAVE or DROP; `data` (ENTER and DROP) replaces the window's drag
 * data; `allowed_actions` is the simulated source's set. A DROP carries
 * the action last set with mv_window_set_drop_action(), or none (then
 * the app sees DRAG_LEAVE, as for a refused OS drop). With `data` NULL the
 * payload of this process's running drag (mv_window_start_drag) is used,
 * and a DROP ends that drag (MV_EVENT_DRAG_FINISHED to its source); with no
 * such drag, an OVER or LEAVE keeps the formats of the ENTER's data. The
 * event is queued like an OS event. MV_ERROR_INVALID_STATE when the window
 * is not a drop target for any format of the data, or for a DROP, OVER or
 * LEAVE without an ENTER first.
 */
MV_WINDOW_API mv_result mv_window_simulate_drop(mv_window *window, uint32_t type, mv_point position,
                                                const mv_drag_data *data, uint32_t allowed_actions);

/* Test hook: deliver `appearance` to the watchers (and to later
 * mv_desktop_get_appearance calls) as if the desktop had sent it; NULL
 * returns to the desktop's own values. */
MV_WINDOW_API mv_result mv_desktop_simulate_appearance(const mv_appearance *appearance);

/* Advance every animation by `ms` now, as if that time had passed (tests,
 * screenshots); runs one frame clock tick. */
MV_UI_API mv_result mv_app_advance_animations(mv_app *app, uint32_t ms);

MV_EXTERN_C_END

#endif /* MIYOV_TESTING_H */
