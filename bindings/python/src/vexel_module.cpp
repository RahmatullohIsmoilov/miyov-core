// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// nanobind module `vexel._vexel` -- Phase 0 skeleton.
//
// Phase 0 only proves the VEXEL_BUILD_PYTHON build path (nanobind, linking
// vexel-ui, importing on Windows and Linux). The Library-mode (`vexel.core`)
// and Framework-mode (`vexel`) APIs are Phase 4, after the C11 ABI freeze.
// Rule for Phase 4: every call that lays out, renders or blocks on events
// runs under nb::gil_scoped_release.

#include <nanobind/nanobind.h>

#include <vexel/vexel.h>

namespace nb = nanobind;

NB_MODULE(_vexel, m) {
    m.doc() = "VexelUI native module (Phase 0 skeleton; full bindings in Phase 4)";
    m.def("api_version", &vx_api_version, "Runtime C ABI version (packed major.minor.patch).");
    m.def("api_version_string", &vx_api_version_string, "Runtime C ABI version as text.");
}
