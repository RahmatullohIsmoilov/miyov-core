// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Minimal dependency-free test harness for Phase 0.

#pragma once

#include <cstdio>
#include <cstdlib>
#include <string>

namespace mv_test {
// Environment variable or "" (MSVC rejects std::getenv as unsafe).
inline std::string test_env(const char *name) {
#if defined(_MSC_VER)
    char *value = nullptr;
    size_t length = 0;
    std::string result;
    if (_dupenv_s(&value, &length, name) == 0 && value != nullptr) {
        result = value;
    }
    std::free(value);
    return result;
#else
    const char *value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

inline int &failures() {
    static int count = 0;
    return count;
}
} // namespace mv_test

#define MV_CHECK(cond)                                                                             \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);          \
            ++mv_test::failures();                                                                 \
        }                                                                                          \
    } while (0)

#define MV_CHECK_EQ(a, b) MV_CHECK((a) == (b))

#define MV_TEST_MAIN_END()                                                                         \
    do {                                                                                           \
        if (mv_test::failures() != 0) {                                                            \
            std::fprintf(stderr, "%d check(s) failed\n", mv_test::failures());                     \
            return EXIT_FAILURE;                                                                   \
        }                                                                                          \
        std::puts("all checks passed");                                                            \
        return EXIT_SUCCESS;                                                                       \
    } while (0)
