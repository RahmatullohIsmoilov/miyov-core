# Patched AccessKit for MiyovUI

MiyovUI publishes its accessibility tree through
[AccessKit](https://github.com/AccessKit/accesskit) (accesskit-c 0.24.0,
MIT OR Apache-2.0). The released adapters do not yet expose a few things
MiyovUI's widgets publish, so MiyovUI builds accesskit-c with the patches in
`patches/`:

| What | Windows (Narrator, UI Automation) | Linux (Orca, AT-SPI) |
|---|---|---|
| Menu access keys (`access_key`) | `AccessKey` property ("Alt+F" on a menu title, "N" on an item) | Action key binding, mnemonic part (`<Alt>f;;`) |
| Keyboard shortcuts (`keyboard_shortcut`) | `AcceleratorKey` property ("Ctrl+N") | Action key binding, accelerator part (`n;;<Control>n`) |
| Table row and column counts (`row_count`, `column_count`) | `Grid` and `Table` patterns: `RowCount`, `ColumnCount`, `GetItem`, column and row headers | `org.a11y.atspi.Table`: `NRows`, `NColumns`, `GetAccessibleAt`, `GetColumnHeader`, row selection |
| Cell positions (`row_index`, `column_index`, spans) | `GridItem` and `TableItem` patterns: `Row`, `Column`, spans, `ContainingGrid`, header items | `org.a11y.atspi.TableCell`: `Position`, spans, `Table`, header cells |
| Expanded and collapsed (`expanded`) | (already in 0.24.0) | `EXPANDABLE` plus `EXPANDED` or `COLLAPSED` on every node that has the property, not only on some roles, so Orca reads "src, expanded" in a tree |
| Value of a closed combo box (`value`, no text runs) | (already in 0.24.0) | `org.a11y.atspi.Text` exposing the value, with `text-changed` events when it changes, which is where Orca reads a combo box's value ("Date, 2026-12-15, combo box") |
| Language of the texts (`language`, inherited from the window) | (already in 0.24.0: `Culture`) | `Locale` property of every node and `Document.GetLocale`, as a Unix locale ("de_AT"), which is where Orca 50 and later picks its voice from (Ubuntu 24.04 has 46.1, which goes by the text attribute alone) |

Tables are virtualized: only the rows on screen are published, so
`GetItem` / `GetAccessibleAt` for a row off screen returns nothing, the
way browsers do for virtual grids.

The patches touch `accesskit_windows` 0.35.3, `accesskit_atspi_common`
0.21.2 and `accesskit_unix` 0.24.2, the versions accesskit-c 0.24.0's
`Cargo.lock` pins. The C API (`accesskit.h`) is unchanged. They are written
to be offered upstream.

## How it is built and used

- `.github/workflows/accesskit.yml` runs `build_accesskit.py` on Linux
  (Linux x86_64/x86, MinGW x86_64/x86) and Windows (MSVC x86_64/x86/arm64)
  and publishes one zip, in accesskit-c's own layout, as the release
  `accesskit-c-0.24.0-miyov.N` of this repository (`vexel.1` and `vexel.2`
  before the project was renamed).
- `cmake/MiyovA11y.cmake` downloads that zip pinned by SHA-256. Building
  MiyovUI needs no Rust toolchain.
- Every download the script makes is checked: the accesskit-c release
  against its SHA-256 in the script, each crate against accesskit-c's
  `Cargo.lock`.

To build it yourself (needs Rust and Python 3.12):

```bash
python3 third_party/accesskit/build_accesskit.py --out /tmp/accesskit --target x86_64-unknown-linux-gnu
cmake --preset linux-release -DFETCHCONTENT_SOURCE_DIR_MIYOV_ACCESSKIT=/tmp/accesskit
```

## Changing the patches

1. Edit the crates and regenerate the patch with `git diff` against the
   pristine crate from crates.io.
2. Bump `BUILD` in `.github/workflows/accesskit.yml` and
   `MIYOV_ACCESSKIT_BUILD` in `cmake/MiyovA11y.cmake` (a published release
   is never replaced).
3. Push. When the workflow has published the release, put the SHA-256 from
   its summary into `MIYOV_ACCESSKIT_SHA256`.
