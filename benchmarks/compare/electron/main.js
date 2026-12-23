// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Comparison benchmark: the window with Electron. build.py copies ../web
// next to this file.
const { app, BrowserWindow, Menu, nativeTheme } = require("electron");
const path = require("path");

nativeTheme.themeSource = "dark";
Menu.setApplicationMenu(null);
app.whenReady().then(() => {
  const window = new BrowserWindow({ width: 640, height: 420, title: "Compare", backgroundColor: "#202020" });
  window.loadFile(path.join(__dirname, "web", "index.html"));
});
app.on("window-all-closed", () => app.quit());
