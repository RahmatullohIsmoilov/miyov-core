# vexel-core

The open-source core of **VexelUI**: a dual-mode GUI engine with a C++20
engine behind a strict C11 ABI, plus Python bindings. Licensed under
[Apache-2.0](LICENSE).

This is the **Phase 0** scaffold: modular CMake targets, the public C11
headers, the plugin hooks, headless stub backends, and the CI gates. Real
Win32/Wayland/X11 windows and GPU rendering arrive in Phase 1.

## Layout

```
include/vexel/          Public C11 ABI (the only thing consumers and vexel-pro see)
  base.h                export macros, vx_api_version(), vx_result error codes, POD types
  window.h  render.h  text.h  layout.h  a11y.h
  vexel.h               master header: everything + vx_app_* + plugin hooks
src/lib/<module>/       Layer 1 (libvexel), C++20, private *_impl.hpp per module
src/framework/          Layer 2 (vexel-ui), includes only <vexel/*.h>
bindings/python/        nanobind: `import vexel` and `import vexel.core`
examples/library_mode/hello_window.cpp     caller-owned loop
examples/framework_mode/hello_app.cpp      vx_app_run()
tests/                  unit tests + generated C11/C++20 header checks
cmake/                  warnings/sanitizers, size gate, layering gate
.github/workflows/ci.yml
```

## Targets

| Target | Layer | Links | Notes |
|---|---|---|---|
| `vexel-base` | 1 | nothing | version + error strings, shared by all modules |
| `vexel-window` | 1 | base | event loop, damage coalescing, chrome presets, hit-test hook |
| `vexel-render` | 1 | base | canvas, clip stack, `vx_register_render_pass` |
| `vexel-text` | 1 | base | text context, font registry (shaping in Phase 2) |
| `vexel-layout` | 1 | base | flex solver subset (full Flexbox/Grid in Phase 2) |
| `vexel-a11y` | 1 | base | accessibility node tree (AccessKit in Phase 2) |
| `vexel-ui` | 2 | all Layer 1 | `vx_app_run`, `vx_register_widget_class`, `vx_register_theme` |

Layer 1 modules never link each other (render consumes a `vx_surface_desc`, so
it doesn't need window). Each has a `Vexel::<name>` alias and is exported for
`find_package(VexelCore)`.

## Options

| Option | Default | Effect |
|---|---|---|
| `VEXEL_ENABLE_SANITIZERS` | OFF | GCC/Clang: ASan + UBSan (+ LeakSanitizer). MSVC: ASan (MSVC has no UBSan). |
| `VEXEL_BUILD_PYTHON` | OFF | Build the nanobind module (`pip install nanobind` first). |
| `VEXEL_BUILD_FRAMEWORK` | ON | Build `vexel-ui`. OFF proves Layer 1 stands alone. |
| `VEXEL_BUILD_EXAMPLES` / `VEXEL_BUILD_TESTS` | ON at top level | |
| `VEXEL_WARNINGS_AS_ERRORS` | ON | `-Werror` / `/WX` |
| `VEXEL_MAX_BINARY_BYTES` | 5000000 | size gate for stripped `hello_window` |
| `BUILD_SHARED_LIBS` | OFF | shared modules with per-module export macros |

## CI gates (`.github/workflows/ci.yml`)

1. Every public header compiles standalone with `-std=c11 -Wpedantic -pedantic-errors -Werror` (GCC and Clang) and as C++20. The same check also runs inside every CMake build (`vexel-c11-header-check`), MSVC included.
2. `vexel-window` builds and passes tests in a build where `vexel-ui` doesn't exist.
3. Linux GCC, Linux Clang and Windows MSVC builds with warnings as errors.
4. Sanitizers: GCC and Clang ASan+UBSan, MSVC ASan.
5. Stripped `hello_window` must be under 5 MB (currently about 47 KB on Linux).
6. `layering` test: `src/framework` may include only `<vexel/*.h>`.
7. Python bindings build and pass on Windows and Linux.

## Build on Windows 11 (MSVC)

Needs Visual Studio 2022 with "Desktop development with C++" (it includes
CMake and Ninja). Open **x64 Native Tools Command Prompt for VS 2022**:

```bat
cd path\to\vexel-core
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release
build\windows-release\examples\hello_window.exe --dump hello.ppm
```

Sanitizer build (ASan; run from the same prompt so the ASan DLL is on PATH):

```bat
cmake --preset windows-asan
cmake --build --preset windows-asan
ctest --preset windows-asan
```

Python bindings: `py -m pip install nanobind`, then use the `windows-python`
preset and `set PYTHONPATH=build\windows-python\bindings\python`.

You can also open the folder in Visual Studio (File > Open > Folder); it picks
up `CMakePresets.json` automatically.

## Build on Ubuntu 24.04

```bash
sudo apt install build-essential cmake ninja-build clang libclang-rt-18-dev python3-pip
cmake --preset linux-release && cmake --build --preset linux-release && ctest --preset linux-release
./build/linux-release/examples/hello_window --dump hello.ppm

# ASan + UBSan (GCC by default; add -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_COMPILER=clang for Clang)
cmake --preset linux-asan && cmake --build --preset linux-asan && ctest --preset linux-asan

# Python bindings
python3 -m pip install nanobind   # use a venv on 24.04
cmake --preset linux-python && cmake --build --preset linux-python && ctest --preset linux-python
PYTHONPATH=build/linux-python/bindings/python python3 -c "import vexel, vexel.core; print(vexel.__version__)"
```

`libclang-rt-18-dev` is only needed for Clang sanitizer builds.

## Plugin hooks (for vexel-pro)

`vexel.h` declares three registration entry points. Each takes a vtable that
starts with `struct_size` and `abi_version`, so the host rejects plugins built
for an incompatible ABI (`VX_ERROR_ABI_MISMATCH`) and can append fields in minor
versions:

- `vx_register_widget_class(const vx_widget_class_vtable*, vx_widget_class_id*)`
- `vx_register_render_pass(const vx_render_pass_vtable*, vx_render_pass_id*)`
- `vx_register_theme(const vx_theme_vtable*, vx_theme_id*)`

A plugin library exports `vx_plugin_entry` (`VX_PLUGIN_ENTRY_SYMBOL`); the
loader for it lands in Phase 5.

## Phase 0 limits

- The window backend is headless: windows have no OS surface, but the event
  model (resize, coalesced dirty-rect paints, close, blocking waits,
  cross-thread wakeups) is the real one.
- The renderer is a CPU canvas supporting clear, rects, rounded rects and
  clipping. Gradients and shadows return `VX_ERROR_NOT_IMPLEMENTED`.
- Font loading, shaping, Grid layout and the AccessKit publish return
  `VX_ERROR_NOT_IMPLEMENTED`.
