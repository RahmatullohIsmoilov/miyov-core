# Comparison benchmark

The same small window (a sidebar with a button and five folders, a list of
twelve rows, dark colors, 640 x 420) made with:

| Folder | Toolkit | Version |
|---|---|---|
| `win32` | plain Win32, Direct2D and DirectWrite: the baseline | Windows SDK |
| `miyov` | MiyovUI, Framework mode | this repository |
| `imgui` | Dear ImGui with its Win32 and Direct3D 11 backends | 1.92.9 |
| `qt` | Qt Widgets | 6.8 LTS |
| `tauri` + `web` | Tauri, which uses Windows' WebView2 | 2.13.1 |
| `electron` + `web` | Electron | 45.8.2 |

`compare.cpp` starts each of them and measures from outside, over **every
process** that the app starts, in the same way for all:

| | How |
|---|---|
| Idle memory | private working set, the "Memory" column of Task Manager, 30 s after the start |
| Memory after 2 s | the same, early: some toolkits, MiyovUI among them, give memory back when they are idle |
| Idle CPU, wakeups | CPU time and context switches of all threads during 10 s, from 20 s after the start on |
| Startup | from `CreateProcess` until the blue button is seen in a copy of the screen |
| Size to ship | all files that the app needs next to it; WebView2 and the C++ runtime for Qt are not counted, which favors Tauri and Qt |

The apps run in rounds, one of each kind per round, so that anything slow on
the computer hits all alike. The table has the medians of 10 starts (the first
one is in its own column) and 3 idle runs. The window stays in front and
nobody touches it.

## Run it

In a developer prompt of Visual Studio, with CMake, Ninja, Python, Rust and
Node.js, and `QT_ROOT_DIR` set to a Qt folder such as
`C:\Qt\6.8.3\msvc2022_64`. Toolkits whose tools are missing are left out.

```
python benchmarks\compare\build.py C:\compare
C:\compare\compare.exe
```

The folder can be copied to another computer, which then needs no tools. It
takes about 20 minutes; `--starts 3 --idle-runs 1` makes a quick check. Leave
the mouse and the keyboard alone meanwhile. The results are in `results.md`
and `results.json`.

`.github/workflows/benchmark.yml` builds and runs all of this on GitHub's
Windows machines, which have no graphics card. Drawing then runs on the CPU, so
take numbers for publication from a real computer.
