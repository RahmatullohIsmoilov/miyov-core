# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors

# Library mode: links only Layer 1 modules (no vexel-ui).
add_executable(hello_window library_mode/hello_window.cpp)
target_link_libraries(hello_window PRIVATE vexel-window vexel-render)
vexel_configure_target(hello_window)
if(MSVC)
    # std::fopen is standard C++; silence MSVC's "use fopen_s" deprecation.
    target_compile_definitions(hello_window PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

if(VEXEL_BUILD_FRAMEWORK)
    # Framework mode: vx_app_run() owns the loop.
    add_executable(hello_app framework_mode/hello_app.cpp)
    target_link_libraries(hello_app PRIVATE vexel-ui)
    vexel_configure_target(hello_app)
endif()
