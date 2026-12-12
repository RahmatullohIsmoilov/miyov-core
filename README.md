# vexel-core

The open-source core of **VexelUI**: a dual-mode GUI engine with a C++20
engine behind a strict C11 ABI. Licensed under [Apache-2.0](LICENSE).

This is the **Phase 0** scaffold from the master plan: modular CMake targets,
the public C11 ABI headers with plugin hooks, a minimal `hello_window` stub,
and the CI gates. Nothing from later phases is implemented.

> **Placeholders:** every entry point whose real implementation belongs to a
> later phase is tagged `PHASE 0 PLACEHOLDER` in its header and source, with
> the phase that implements it. Most return `VX_ERROR_NOT_IMPLEMENTED`; a few
> (headless window backend, CPU canvas, stored-but-unused callbacks) are
> stand-ins. Search for that tag before relying on any behavior:
> `grep -rn "PHASE 0 PLACEHOLDER" include src`.

> **ABI status: unfrozen.** The C11 ABI (`VX_API_VERSION` 0.0.x) may change
> in any way until the v0.1 freeze in Phase 4.

## Layout

```
include/vexel/          Public C11 ABI (the only thing consumers and vexel-pro see)
  base.h                export macros, vx_api_version(), vx_result error codes, POD types
  window.h  render.h  text.h  layout.h
  a11y.h                accessibility tree, shaped after the AccessKit C bridge (Phase 2)
  vexel.h               master header: includes all of the above + vx_app_* + plugin hooks
src/lib/<module>/       Layer 1 (libvexel), C++20, private *_impl.hpp per module
src/framework/          Layer 2 (vexel-ui), includes only <vexel/*.h>
bindings/python/        VEXEL_BUILD_PYTHON skeleton (full bindings: Phase 4)
examples/library_mode/hello_window.cpp
tests/                  unit tests + generated C11/C++20 header checks
cmake/                  warnings/sanitizers, size gate, layering gate
.github/workflows/ci.yml
```

`base.h` and `a11y.h` go beyond the five headers the plan lists: `base.h`
holds the error codes and types every module shares, and `a11y.h` is the
public header for the `vexel-a11y` target. `vexel.h` includes both.

## Targets

| Target | Layer | Links | Phase 0 state |
|---|---|---|---|
| `vexel-base` | 1 | nothing | version + error strings, shared by all modules |
| `vexel-window` | 1 | base | headless backend: caller-owned loop, dirty-rect invalidation, close, wakeups |
| `vexel-render` | 1 | base | minimal CPU canvas (clear, solid rects), `vx_register_render_pass` |
| `vexel-text` | 1 | base | text context + font registry; shaping is Phase 2 |
| `vexel-layout` | 1 | base | node tree; Flexbox/Grid solver is Phase 2 |
| `vexel-a11y` | 1 | base | in-memory tree; AccessKit publish is Phase 2 |
| `vexel-ui` | 2 | all Layer 1 | `vx_app_run` loop, `vx_register_widget_class`, `vx_register_theme` |

Layer 1 modules never link each other (render consumes a `vx_surface_desc`
instead of a window).

## Options

| Option | Default | Effect |
|---|---|---|
| `VEXEL_ENABLE_SANITIZERS` | OFF | GCC/Clang: ASan + UBSan (+ LeakSanitizer on Linux). MSVC: ASan only. |
| `VEXEL_BUILD_PYTHON` | OFF | Builds the nanobind module skeleton (`pip install nanobind` first). |
| `VEXEL_BUILD_FRAMEWORK` | ON | Build `vexel-ui`. OFF proves Layer 1 stands alone. |
| `VEXEL_BUILD_EXAMPLES` / `VEXEL_BUILD_TESTS` | ON at top level | |
| `VEXEL_WARNINGS_AS_ERRORS` | ON | `-Werror` / `/WX` |
| `VEXEL_MAX_BINARY_BYTES` | 5000000 | size gate for stripped `hello_window` |

### Sanitizer split between Windows and Linux

MSVC has no UndefinedBehaviorSanitizer, and LeakSanitizer isn't available
with MSVC either. So `VEXEL_ENABLE_SANITIZERS=ON` gives:

- **Linux, GCC and Clang:** ASan + UBSan + LeakSanitizer, no recovery.
- **Windows, MSVC:** ASan only.

UBSan and leak coverage for the shared code therefore comes from the Linux CI
jobs. Platform-specific Windows code added in Phase 1 is covered by ASan only.

## CI gates (`.github/workflows/ci.yml`)

All gates pass on both Windows (MSVC, windows-2022) and Linux (GCC and Clang,
ubuntu-24.04), on the current Phase 0 commit.

**What "Windows verified" means in Phase 0:** the code compiles with MSVC
under `/W4 /WX` (including the C11 header check), the unit tests pass, they
pass again under MSVC ASan, and `hello_window.exe` stays under the size
ceiling. Every test runs on the headless backend. Nothing in Phase 0 opens a
real Win32 window, so borderless DWM chrome, `WM_NCHITTEST`,
`WM_DPICHANGED` and Direct2D rendering are unverified until Phase 1.

1. Every public header compiles standalone with `-std=c11 -Wpedantic -pedantic-errors -Werror` (GCC and Clang) and as C++20. The same check runs inside every CMake build (`vexel-c11-header-check`), MSVC included.
2. `vexel-window` builds and passes its tests in a build where `vexel-ui` doesn't exist.
3. Linux GCC, Linux Clang and Windows MSVC builds with warnings as errors.
4. Sanitizers: GCC and Clang ASan+UBSan, MSVC ASan (see above).
5. Stripped `hello_window` must be under 5 MB (about 45 KB today on both platforms).
6. `layering` test: `src/framework` may include only `<vexel/*.h>`.
7. `VEXEL_BUILD_PYTHON` builds and imports on Windows and Linux.

## Build on Windows 11 (MSVC)

Needs Visual Studio 2022 with "Desktop development with C++" (includes CMake
and Ninja). Open **x64 Native Tools Command Prompt for VS 2022**:

```bat
cd path\to\vexel-core
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release
build\windows-release\examples\hello_window.exe
```

ASan build (run from the same prompt so the ASan DLL is on PATH):

```bat
cmake --preset windows-asan
cmake --build --preset windows-asan
ctest --preset windows-asan
```

Visual Studio can also open the folder directly (File > Open > Folder) and
uses `CMakePresets.json`.

## Build on Ubuntu 24.04

```bash
sudo apt install build-essential cmake ninja-build clang libclang-rt-18-dev
cmake --preset linux-release && cmake --build --preset linux-release && ctest --preset linux-release
./build/linux-release/examples/hello_window

# ASan + UBSan (GCC by default; add -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ for Clang)
cmake --preset linux-asan && cmake --build --preset linux-asan && ctest --preset linux-asan
```

`libclang-rt-18-dev` is only needed for Clang sanitizer builds.

## Plugin hooks (for vexel-pro)

`vexel.h` declares three registration entry points. Each takes a vtable that
starts with `struct_size` and `abi_version`, so the host rejects plugins built
for an incompatible ABI (`VX_ERROR_ABI_MISMATCH`):

- `vx_register_widget_class(const vx_widget_class_vtable*, vx_widget_class_id*)`
- `vx_register_render_pass(const vx_render_pass_vtable*, vx_render_pass_id*)`
- `vx_register_theme(const vx_theme_vtable*, vx_theme_id*)`

Dynamic plugin loading and `find_package(VexelCore)` packaging come with
vexel-pro in Phase 5.
