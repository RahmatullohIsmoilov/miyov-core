# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors

# Library mode: links only Layer 1 modules (no vexel-ui).
add_executable(hello_window library_mode/hello_window.cpp)
target_link_libraries(hello_window PRIVATE vexel-window vexel-render)
vexel_configure_target(hello_window)
