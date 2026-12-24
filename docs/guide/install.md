# Install

## Python

```
pip install miyov-ui
```

For a test version (alpha, beta or release candidate), add `--pre`.

Python 3.10 or newer, on 64-bit Windows 10 or 11, or on Linux with glibc 2.28
or newer (Ubuntu 20.04, Debian 10, Fedora 29 and later). The package is under
5 MB and needs no other package.

To build it from a copy of the source instead, run `pip install .` there. That
needs a C++20 compiler and CMake.

## C and C++

With CMake, from a copy of the source:

```cmake
add_subdirectory(miyov-core)
target_link_libraries(my_app PRIVATE miyov-ui)
```

Or install it and use `find_package(MiyovCore)`. The vcpkg port is in
`ports/miyov-core`; the README of the repository shows both.

## Linux

The windows need nothing that a desktop does not have. The engine opens X11 or
Wayland, xkbcommon, fontconfig and Vulkan while it runs, and does without
Vulkan where there is none. For color emoji, have the font of your distribution
installed: `fonts-noto-color-emoji` on Debian and Ubuntu,
`google-noto-color-emoji-fonts` on Fedora.
