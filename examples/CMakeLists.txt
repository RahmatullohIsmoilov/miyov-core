# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors

# Library mode: links only Layer 1 modules (no vexel-ui).
add_executable(hello_window library_mode/hello_window.cpp)
target_link_libraries(hello_window PRIVATE vexel-window vexel-render)
vexel_configure_target(hello_window)

# Phase 2 manual check: multi-line multi-script editing, IME composition and
# screen readers (Narrator / Accessibility Insights, Orca).
add_executable(text_editor library_mode/text_editor.cpp)
target_link_libraries(text_editor PRIVATE vexel-window vexel-render vexel-text vexel-a11y)
vexel_configure_target(text_editor)

# Framework mode (Layer 2): all 12 core widgets, chrome presets switched at
# runtime, vx_app_run(). Also the child process of the startup, idle and
# 10,000-row list memory budgets.
if(VEXEL_BUILD_FRAMEWORK)
    add_executable(hello_app framework_mode/hello_app.cpp)
    target_link_libraries(hello_app PRIVATE vexel-ui)
    vexel_configure_target(hello_app)

    add_executable(widget_gallery framework_mode/widget_gallery.cpp)
    target_link_libraries(widget_gallery PRIVATE vexel-ui)
    vexel_configure_target(widget_gallery)

    # Phase 4: the 12 widgets of the core widget pack; also the child
    # process of the pack's startup, idle and memory-under-load budgets.
    add_executable(widget_pack_gallery framework_mode/widget_pack_gallery.cpp)
    target_link_libraries(widget_pack_gallery PRIVATE vexel-ui)
    vexel_configure_target(widget_pack_gallery)

    # Phase 5: several windows, a pop-out, drag and drop, native dialogs, a
    # tray icon and notifications; also the child process of the idle
    # budgets with a tray icon and three windows open.
    add_executable(desktop_demo framework_mode/desktop_demo.cpp)
    target_link_libraries(desktop_demo PRIVATE vexel-ui)
    vexel_configure_target(desktop_demo)

    # Phase 6: widget pack 2, animations, theming, models, languages,
    # printing and the inspector; also the child process of their idle
    # and memory-under-load budgets.
    add_executable(app_features_gallery framework_mode/app_features_gallery.cpp)
    target_link_libraries(app_features_gallery PRIVATE vexel-ui)
    vexel_configure_target(app_features_gallery)
endif()
