# Contributing to miyov-core

Thank you for helping. Bug reports and pull requests are both welcome.

## Report a bug

Say what you did, what you expected and what happened. Add your system (Windows
build, or distribution, desktop and X11 or Wayland), and for drawing problems the
output of `hello_window --verbose`, which names the graphics card and the
renderer.

## Send a change

Before you open it:

- Build and test with the presets: `cmake --preset linux-release` (or
  `windows-release`), `cmake --build --preset linux-release`, and
  `ctest --test-dir build/linux-release -LE native`.
- Warnings are errors, with GCC, Clang and MSVC. CI also runs AddressSanitizer
  and UndefinedBehaviorSanitizer.
- The headers in `include/miyov/` are C11 and only grow: new functions, new enum
  values, new fields at the end of structures that begin with `struct_size`.
  `test_abi` checks that.
- `src/framework` may use only those public headers.
- Add a test that fails without your change.

A change to the public headers, a new widget or a new dependency is easier to
discuss in an issue first.
