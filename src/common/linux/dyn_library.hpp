// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Linux libraries opened when they are first needed instead of at program
// start, so one binary runs on systems without them (a machine without
// Wayland, a minimal container) and a process loads only what it uses.
//
// A library is a struct of function pointers with the names of the
// functions. The header that declares one then maps each name to its pointer,
// so code calls the functions as usual, after load() returned true. Each
// module that includes the header has its own copy of the struct. Libraries
// are never closed: some leave exit handlers and thread data behind.

#ifndef MIYOV_COMMON_LINUX_DYN_LIBRARY_HPP
#define MIYOV_COMMON_LINUX_DYN_LIBRARY_HPP

#include <dlfcn.h>

namespace miyov::dyn {

// `out` receives the address of `name`; false when the library lacks it.
template <typename Fn> bool symbol(void *lib, const char *name, Fn *&out) {
    out = reinterpret_cast<Fn *>(dlsym(lib, name));
    return out != nullptr;
}

} // namespace miyov::dyn

// One pointer per function and a load() that fills them all, once.
#define MV_DYN_MEMBER(fn) decltype(&::fn) fn = nullptr;
#define MV_DYN_SYMBOL(fn) ok = symbol(lib, #fn, fn) && ok;
#define MV_DYN_LIBRARY(type, soname, FUNCTIONS)                                                    \
    struct type {                                                                                  \
        FUNCTIONS(MV_DYN_MEMBER)                                                                   \
        bool load() {                                                                              \
            static const bool loaded = open_library();                                             \
            return loaded;                                                                         \
        }                                                                                          \
                                                                                                   \
      private:                                                                                     \
        bool open_library() {                                                                      \
            void *lib = dlopen(soname, RTLD_NOW | RTLD_LOCAL);                                     \
            if (lib == nullptr) {                                                                  \
                return false;                                                                      \
            }                                                                                      \
            bool ok = true;                                                                        \
            FUNCTIONS(MV_DYN_SYMBOL)                                                               \
            return ok;                                                                             \
        }                                                                                          \
    }

#endif // MIYOV_COMMON_LINUX_DYN_LIBRARY_HPP
