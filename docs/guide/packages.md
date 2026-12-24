# Packages of your app

The people who use your app have no Python and no compiler. `miyov package` makes
what they expect: an installer on Windows, a `.deb`, `.rpm`, AppImage or Flatpak
on Linux. It is optional and comes with `miyov-ui`.

```
miyov package --init
```

writes a `miyov.toml`. Fill it in:

```toml
[app]
id = "com.example.Notes"
name = "Notes"
version = "1.0.0"
summary = "Write things down"
publisher = "Example Ltd"
contact = "hello@example.com"
icon = "icon.png"

[python]
main = "notes.py"
requirements = []

[files]
include = ["assets"]
```

For an app in C or C++, `[native]` with `program = "build/notes"` replaces
`[python]`. Then run it, on each system that you want packages for:

```
miyov package
```

The packages are in `dist/`. The README of the repository lists the formats, the
tools they need, and how to sign them. MiyovUI needs no certificate; a signed
installer uses yours.
