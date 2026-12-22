# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The VexelUI Authors
#
# Phase 0: nanobind module skeleton `vexel._vexel`, importable as
#   import vexel.core   (Library mode, Layer 1)
#   import vexel        (Framework mode, Layer 2)
# The real Python API is Phase 4 (after the C11 ABI freeze).

find_package(Python 3.9 REQUIRED COMPONENTS Interpreter Development.Module)

if(NOT nanobind_DIR AND NOT nanobind_ROOT)
    execute_process(
        COMMAND "${Python_EXECUTABLE}" -m nanobind --cmake_dir
        OUTPUT_VARIABLE nanobind_ROOT
        OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE nb_result)
    if(NOT nb_result EQUAL 0)
        message(FATAL_ERROR "nanobind not found. Install it with: ${Python_EXECUTABLE} -m pip install nanobind")
    endif()
endif()
find_package(nanobind CONFIG REQUIRED)

set(VEXEL_PY_PACKAGE_DIR "${CMAKE_CURRENT_BINARY_DIR}/vexel")

nanobind_add_module(_vexel NB_STATIC src/vexel_module.cpp src/core_module.cpp)
target_link_libraries(_vexel PRIVATE vexel-ui)
# Strict warnings apply to our binding code; CPython and nanobind headers are
# third-party and are included as SYSTEM so they cannot fail -Werror.
target_include_directories(_vexel SYSTEM PRIVATE ${Python_INCLUDE_DIRS})
foreach(nb_target nanobind-static nanobind-static-abi3)
    if(TARGET ${nb_target})
        get_target_property(nb_includes ${nb_target} INTERFACE_INCLUDE_DIRECTORIES)
        if(nb_includes)
            set_property(TARGET ${nb_target} APPEND PROPERTY
                INTERFACE_SYSTEM_INCLUDE_DIRECTORIES ${nb_includes})
        endif()
    endif()
endforeach()
vexel_configure_target(_vexel)
set_target_properties(_vexel PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${VEXEL_PY_PACKAGE_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_DEBUG "${VEXEL_PY_PACKAGE_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_RELEASE "${VEXEL_PY_PACKAGE_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_RELWITHDEBINFO "${VEXEL_PY_PACKAGE_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_MINSIZEREL "${VEXEL_PY_PACKAGE_DIR}")

# Pure-Python package files next to the native module, so
# PYTHONPATH=<build>/bindings/python works without installing.
foreach(py __init__.py core.py reload.py)
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/vexel/${py}" "${VEXEL_PY_PACKAGE_DIR}/${py}" COPYONLY)
endforeach()

if(VEXEL_BUILD_TESTS)
    add_test(NAME python.bindings
        COMMAND "${Python_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_bindings.py"
                "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(python.bindings PROPERTIES TIMEOUT 60)
    # Phase 5: vexel.core (windows, drag and drop, dialogs, tray,
    # notifications) and vexel (pop-outs, widget drag and drop, dialogs).
    add_test(NAME python.desktop
        COMMAND "${Python_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_desktop.py"
                "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(python.desktop PROPERTIES TIMEOUT 60)
    # Phase 6: widget pack 2, animations, theming, models, i18n, printing,
    # the inspector and hot reload.
    add_test(NAME python.phase6
        COMMAND "${Python_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_phase6.py"
                "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(python.phase6 PROPERTIES TIMEOUT 120)
    # docs/checklists/phase-6.md step 7 on a real window: `python -m
    # vexel.reload ui.py`, ui.py edited and saved, the window read like a
    # screen reader reads it. Labels native (it opens a real window) and
    # python_native: ctest --preset windows-python-native / linux-python-native.
    if(WIN32 AND TARGET test_features_win32)
        add_test(NAME native.hot_reload.win32
            COMMAND test_features_win32 --hot-reload "${Python_EXECUTABLE}" "${CMAKE_CURRENT_BINARY_DIR}")
        set_tests_properties(native.hot_reload.win32 PROPERTIES
            LABELS "native;python_native" TIMEOUT 120 RUN_SERIAL TRUE)
    elseif(UNIX AND NOT APPLE)
        set(vx_native "${PROJECT_SOURCE_DIR}/tests/native")
        add_test(NAME native.hot_reload.x11
            COMMAND sh "${vx_native}/x11_session.sh" nowm sh "${vx_native}/atspi_session.sh"
                    sh "${vx_native}/hot_reload_x11.sh" "${Python_EXECUTABLE}" "${CMAKE_CURRENT_BINARY_DIR}"
                    "${vx_native}/hot_reload_check.py")
        set_tests_properties(native.hot_reload.x11 PROPERTIES
            LABELS "native;python_native" TIMEOUT 120 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE
            ENVIRONMENT "VEXEL_WINDOW_BACKEND=x11")
    endif()
endif()
