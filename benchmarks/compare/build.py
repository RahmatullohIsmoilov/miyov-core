#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""Builds the comparison benchmark on Windows: the same window with every
toolkit, and compare.exe, into one folder that can be copied to another
computer. Run it in a developer prompt of Visual Studio.

Needs CMake and Ninja. A toolkit whose tools are missing is left out: Qt
(set QT_ROOT_DIR to a folder such as C:\\Qt\\6.8.3\\msvc2022_64), Rust for
Tauri, Node.js for Electron.

Usage: build.py [output folder] [--require-all]
"""

import os
import pathlib
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
WORK = HERE.parents[1] / "build" / "compare"


def run(*command, cwd=HERE):
    print(">", *command, flush=True)
    subprocess.run([shutil.which(str(command[0])) or str(command[0]), *map(str, command[1:])], cwd=cwd, check=True)


def fresh(folder):
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir(parents=True)
    return folder


def main():
    arguments = [a for a in sys.argv[1:] if not a.startswith("--")]
    output = fresh(pathlib.Path(arguments[0]).resolve() if arguments else WORK / "out")
    qt = os.environ.get("QT_ROOT_DIR")
    apps, missing = [], []

    build = WORK / "cpp"
    run("cmake", "-S", HERE, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
        *([f"-DCMAKE_PREFIX_PATH={qt}"] if qt else []))
    run("cmake", "--build", build)
    shutil.copy2(build / "compare.exe", output)

    def add(name, program, arguments="", note=""):
        apps.append("\t".join((name, program, arguments, note)))

    def add_cpp(folder):
        shutil.copy2(build / f"app_{folder}.exe", fresh(output / folder))

    add_cpp("win32")
    add("Win32 + Direct2D", "win32/app_win32.exe", "",
        "the baseline; draws a picture of the window, without focus, scrolling or screen reader support")
    add_cpp("miyov")
    add("MiyovUI", "miyov/app_miyov.exe")
    add_cpp("imgui")
    add("Dear ImGui", "imgui/app_imgui.exe", "", "draws all the time, as its programs usually do")
    add("Dear ImGui, on demand", "imgui/app_imgui.exe", "--on-demand", "changed to draw only after input")

    if (build / "app_qt.exe").exists() and qt:
        add_cpp("qt")
        run(pathlib.Path(qt) / "bin" / "windeployqt.exe", "--release", "--no-translations", "--no-system-d3d-compiler",
            "--no-opengl-sw", "--no-compiler-runtime", output / "qt" / "app_qt.exe")
        add("Qt Widgets", "qt/app_qt.exe", "", "with the DLLs that windeployqt copies, without the C++ runtime")
    else:
        missing.append("Qt")

    if shutil.which("cargo"):
        run("cargo", "build", "--release", "--locked", "--features", "custom-protocol", "--target-dir",
            WORK / "tauri", cwd=HERE / "tauri")
        shutil.copy2(WORK / "tauri" / "release" / "app_tauri.exe", fresh(output / "tauri"))
        add("Tauri", "tauri/app_tauri.exe", "", "uses the WebView2 that Windows 11 has; its size is not counted")
    else:
        missing.append("Tauri")

    if shutil.which("npm"):
        source = fresh(WORK / "electron")
        for name in ("package.json", "package-lock.json", "main.js"):
            shutil.copy2(HERE / "electron" / name, source)
        shutil.copytree(HERE / "web", source / "web")
        run("npm", "ci", cwd=source)
        run("npx", "electron-packager", ".", "app_electron", "--platform=win32", "--arch=x64", "--asar",
            f"--out={source / 'out'}", cwd=source)
        shutil.copytree(source / "out" / "app_electron-win32-x64", output / "electron")
        add("Electron", "electron/app_electron.exe")
    else:
        missing.append("Electron")

    (output / "apps.txt").write_text("\n".join(apps) + "\n", encoding="utf-8")
    print("built into", output)
    if missing:
        print("left out, because their tools are not here:", ", ".join(missing))
    return 1 if missing and "--require-all" in sys.argv else 0


if __name__ == "__main__":
    sys.exit(main())
