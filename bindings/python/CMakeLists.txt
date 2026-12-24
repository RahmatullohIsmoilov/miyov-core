# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# nanobind module `miyov._miyov`, importable as
#   import miyov.core   (Library mode, Layer 1)
#   import miyov        (Framework mode, Layer 2)

# Wheels (pyproject.toml) for Python 3.12 and newer use the stable ABI, so one
# wheel covers all of them; scikit-build-core then asks for SABIModule.
find_package(Python 3.9 REQUIRED COMPONENTS Interpreter Development.Module ${SKBUILD_SABI_COMPONENT})
set(mv_stable_abi "")
if(SKBUILD_SABI_COMPONENT)
    set(mv_stable_abi STABLE_ABI)
endif()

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

set(MIYOV_PY_PACKAGE_DIR "${CMAKE_CURRENT_BINARY_DIR}/miyov")

nanobind_add_module(_miyov ${mv_stable_abi} NB_STATIC src/miyov_module.cpp src/core_module.cpp)
target_link_libraries(_miyov PRIVATE miyov-ui)
# Strict warnings apply to our binding code; CPython and nanobind headers are
# third-party and are included as SYSTEM so they cannot fail -Werror.
target_include_directories(_miyov SYSTEM PRIVATE ${Python_INCLUDE_DIRS})
foreach(nb_target nanobind-static nanobind-static-abi3)
    if(TARGET ${nb_target})
        get_target_property(nb_includes ${nb_target} INTERFACE_INCLUDE_DIRECTORIES)
        if(nb_includes)
            set_property(TARGET ${nb_target} APPEND PROPERTY
                INTERFACE_SYSTEM_INCLUDE_DIRECTORIES ${nb_includes})
        endif()
    endif()
endforeach()
miyov_configure_target(_miyov)
if(UNIX AND NOT APPLE)
    # Export the module entry point only: the linker then drops what nobody
    # calls in the static libraries (AccessKit's C API above all), and their
    # symbols never clash with those of another extension module.
    set(mv_exports "${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
    target_link_options(_miyov PRIVATE "LINKER:--version-script=${mv_exports}")
    set_property(TARGET _miyov APPEND PROPERTY LINK_DEPENDS "${mv_exports}")
endif()
set_target_properties(_miyov PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${MIYOV_PY_PACKAGE_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_DEBUG "${MIYOV_PY_PACKAGE_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_RELEASE "${MIYOV_PY_PACKAGE_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_RELWITHDEBINFO "${MIYOV_PY_PACKAGE_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_MINSIZEREL "${MIYOV_PY_PACKAGE_DIR}")

# What goes into a wheel besides miyov/*.py: the native module and the license
# texts of the libraries linked into it.
miyov_third_party_licenses("${CMAKE_CURRENT_BINARY_DIR}/THIRD_PARTY_LICENSES.txt")
install(TARGETS _miyov LIBRARY DESTINATION miyov COMPONENT python EXCLUDE_FROM_ALL)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/THIRD_PARTY_LICENSES.txt" DESTINATION miyov COMPONENT python EXCLUDE_FROM_ALL)

# `miyov package` puts this program, which starts an app in Python, into the
# packages for Windows. It runs before any other file of the app is loaded,
# so it brings its C runtime.
if(WIN32)
    enable_language(C)
    add_executable(miyov_launcher WIN32 miyov/package/launcher.c)
    target_compile_definitions(miyov_launcher PRIVATE UNICODE _UNICODE)
    set_target_properties(miyov_launcher PROPERTIES OUTPUT_NAME launcher
        MSVC_RUNTIME_LIBRARY "MultiThreaded")
    foreach(config "" _DEBUG _RELEASE _RELWITHDEBINFO _MINSIZEREL)
        set_target_properties(miyov_launcher PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY${config} "${MIYOV_PY_PACKAGE_DIR}/package")
    endforeach()
    if(MSVC)
        target_compile_options(miyov_launcher PRIVATE /W4 /WX /wd4996)
    else()
        target_compile_options(miyov_launcher PRIVATE -Wall -Wextra -Werror)
        target_link_options(miyov_launcher PRIVATE -municode -static)
    endif()
    target_link_libraries(miyov_launcher PRIVATE shell32 user32)
    install(TARGETS miyov_launcher RUNTIME DESTINATION miyov/package COMPONENT python EXCLUDE_FROM_ALL)
endif()

# Pure-Python package files next to the native module, so
# PYTHONPATH=<build>/bindings/python works without installing.
foreach(py __init__.py _aio.py _app.py _base.py _enums.py _locale.py _style.py _widgets.py core.py reload.py py.typed
           _miyov/__init__.pyi _miyov/core.pyi __main__.py
           package/__init__.py package/_bundle.py package/_config.py package/_icon.py package/_linux.py
           package/_windows.py package/templates/app.desktop package/templates/app.metainfo.xml
           package/templates/app.spec package/templates/AppxManifest.xml package/templates/control
           package/templates/flatpak.yml package/templates/setup.nsi)
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/miyov/${py}" "${MIYOV_PY_PACKAGE_DIR}/${py}" COPYONLY)
endforeach()

if(MIYOV_BUILD_TESTS)
    add_test(NAME python.bindings
        COMMAND "${Python_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_bindings.py"
                "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(python.bindings PROPERTIES TIMEOUT 60)
    # miyov.core: drawing, text, layout, the frame loop next to busy Python
    # threads, asyncio.
    add_test(NAME python.library
        COMMAND "${Python_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_library.py"
                "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(python.library PROPERTIES TIMEOUT 120)
    # miyov.core (windows, drag and drop, dialogs, tray,
    # notifications) and miyov (pop-outs, widget drag and drop, dialogs).
    add_test(NAME python.desktop
        COMMAND "${Python_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_desktop.py"
                "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(python.desktop PROPERTIES TIMEOUT 60)
    # widget pack 2, animations, theming, models, i18n, printing,
    # the inspector and hot reload.
    add_test(NAME python.phase6
        COMMAND "${Python_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_phase6.py"
                "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(python.phase6 PROPERTIES TIMEOUT 120)
    # The programs in examples/ that are written in Python.
    add_test(NAME python.examples
        COMMAND "${Python_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_examples.py"
                "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(python.examples PROPERTIES TIMEOUT 60)
    # The Python examples in docs/.
    if(NOT MIYOV_ENABLE_SANITIZERS)
        add_test(NAME python.docs
            COMMAND "${Python_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_docs.py"
                    "${CMAKE_CURRENT_BINARY_DIR}")
        set_tests_properties(python.docs PROPERTIES TIMEOUT 120)
    endif()
    # `miyov package`: makes packages of a small app and starts what is in
    # them. The tool is written in Python, so a sanitizer build, whose
    # programs need their runtime loaded first, has nothing to add.
    if(NOT MIYOV_ENABLE_SANITIZERS)
        add_test(NAME python.package
            COMMAND "${Python_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_package.py"
                    "${CMAKE_CURRENT_BINARY_DIR}")
        set_tests_properties(python.package PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    endif()
    # nanobind reports, when Python exits, objects that a reference cycle or
    # a lost reference kept alive.
    set_tests_properties(python.bindings python.library python.desktop python.phase6 python.examples PROPERTIES
        FAIL_REGULAR_EXPRESSION "nanobind: leaked"
        ENVIRONMENT "MIYOV_LEAK_WARNINGS=1")
    if(MIYOV_ENABLE_SANITIZERS)
        # Python itself is not instrumented: the runtime has to be there
        # before it starts. It frees little at exit, so LeakSanitizer stays
        # off here; the C++ tests run with it.
        execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -print-file-name=libasan.so
            OUTPUT_VARIABLE mv_asan OUTPUT_STRIP_TRAILING_WHITESPACE)
        execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -print-file-name=libstdc++.so
            OUTPUT_VARIABLE mv_stdcxx OUTPUT_STRIP_TRAILING_WHITESPACE)
        set_tests_properties(python.bindings python.library python.desktop python.phase6 python.examples PROPERTIES
            TIMEOUT 300 ENVIRONMENT
            "MIYOV_LEAK_WARNINGS=1;LD_PRELOAD=${mv_asan} ${mv_stdcxx};ASAN_OPTIONS=detect_leaks=0;UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")
    endif()
    # The generated files are up to date with the headers and the bindings.
    add_test(NAME python.enums
        COMMAND "${Python_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/gen_python_enums.py" --check)
    add_test(NAME python.stubs
        COMMAND "${Python_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/gen_python_stubs.py" --check
                "${CMAKE_CURRENT_BINARY_DIR}")
    if(MIYOV_ENABLE_SANITIZERS)
        set_tests_properties(python.stubs PROPERTIES
            ENVIRONMENT "LD_PRELOAD=${mv_asan} ${mv_stdcxx};ASAN_OPTIONS=detect_leaks=0")
    endif()
    set_tests_properties(python.stubs PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
    # The package passes mypy --strict, and wrong use of it is reported.
    add_test(NAME python.types
        COMMAND "${Python_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_types.py"
                "${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(python.types PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180)
    # docs/checklists/phase-6.md step 7 on a real window: `python -m
    # miyov.reload ui.py`, ui.py edited and saved, the window read like a
    # screen reader reads it. Labels native (it opens a real window) and
    # python_native: ctest --preset windows-python-native / linux-python-native.
    if(WIN32 AND TARGET test_features_win32)
        add_test(NAME native.hot_reload.win32
            COMMAND test_features_win32 --hot-reload "${Python_EXECUTABLE}" "${CMAKE_CURRENT_BINARY_DIR}")
        set_tests_properties(native.hot_reload.win32 PROPERTIES
            LABELS "native;python_native" TIMEOUT 120 RUN_SERIAL TRUE)
    elseif(UNIX AND NOT APPLE)
        set(mv_native "${PROJECT_SOURCE_DIR}/tests/native")
        add_test(NAME native.hot_reload.x11
            COMMAND sh "${mv_native}/x11_session.sh" nowm sh "${mv_native}/atspi_session.sh"
                    sh "${mv_native}/hot_reload_x11.sh" "${Python_EXECUTABLE}" "${CMAKE_CURRENT_BINARY_DIR}"
                    "${mv_native}/hot_reload_check.py")
        set_tests_properties(native.hot_reload.x11 PROPERTIES
            LABELS "native;python_native" TIMEOUT 120 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE
            ENVIRONMENT "MIYOV_WINDOW_BACKEND=x11")
    endif()
endif()
