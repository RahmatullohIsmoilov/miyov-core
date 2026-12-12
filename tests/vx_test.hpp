// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Minimal dependency-free test harness for Phase 0.

#pragma once

#include <cstdio>
#include <cstdlib>

namespace vx_test {
inline int &failures() {
    static int count = 0;
    return count;
}
} // namespace vx_test

#define VX_CHECK(cond)                                                                             \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);          \
            ++vx_test::failures();                                                                 \
        }                                                                                          \
    } while (0)

#define VX_CHECK_EQ(a, b) VX_CHECK((a) == (b))

#define VX_TEST_MAIN_END()                                                                         \
    do {                                                                                           \
        if (vx_test::failures() != 0) {                                                            \
            std::fprintf(stderr, "%d check(s) failed\n", vx_test::failures());                     \
            return EXIT_FAILURE;                                                                   \
        }                                                                                          \
        std::puts("all checks passed");                                                            \
        return EXIT_SUCCESS;                                                                       \
    } while (0)
