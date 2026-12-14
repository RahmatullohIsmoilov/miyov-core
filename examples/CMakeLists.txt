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
