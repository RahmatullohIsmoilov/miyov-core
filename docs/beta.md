# Beta notes

Thank you for testing a pre-release of MiyovUI 0.1. It covers what our own
computers cannot: your screens, your graphics card and your desktop.

Versions go from `0.1.0a1` (alpha) over `0.1.0b1` (beta) and `0.1.0rc1` (release
candidate) to `0.1.0`. Until then the interface may still change.

## What to test

1. **Start `hello_window --verbose`** from the test programs. Copy what it prints:
   the graphics card, the renderer, the kind of blur and the scale.
2. **Two monitors with different scales**, such as 100% and 150%. Move the window
   from one to the other, and let it lie across both. Text has to stay sharp, and
   the window must not jump or change its size by itself.
3. **Drag, resize, snap, maximize** the window with the mouse and the keyboard.
4. **Start `widget_gallery` and `app_features_gallery`**, and use them for a few
   minutes. Type in your language if you use an input method.
5. **Memory:** on Windows, run `mem_matrix.cmd` and copy its table.

Which desktops matter most: GNOME and KDE, each with X11 and Wayland, and
graphics cards from Intel, NVIDIA and AMD.

## Good to know

- **Windows: "Transparency effects" have to be on** for the blur behind sidebars
  (Settings, Personalization, Colors). Without them the sidebar has a plain color,
  which is right.
- Windows 11 before 22H2 and Windows 10 draw the blur in another way than newer
  versions. `--verbose` says which one is active.
- GNOME shows tray icons only with an extension.
- Without a graphics driver, Linux draws with the processor. That works, and it is
  slower.
- PDF files contain pictures of the text for now, so it cannot be selected.

## Send it back

Open an issue with the output, a screenshot of what looked wrong, and what your
computer is: system, screens with their scales, graphics card.
