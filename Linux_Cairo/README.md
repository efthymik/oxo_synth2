# Linux port — cairo panel

An alternative Linux editor for the same plugin: the mac / Windows panel redrawn
in its own implementation, on a raw xcb XEmbed window, with the menus, dialogs
and the file picker drawn inside the panel — no zenity, no kdialog, no portal,
no second process. Drawing goes through the **system cairo**, the same library
the default Linux editor (`Linux_Build/`, the shared `DesktopEditor/`) uses, and
text uses fontconfig faces on cairo — so both Linux panels need the same runtime
and neither vendors a rasterizer. It ships the same engine, state, banks and
MIDI mapping as the other ports; only the editor differs.

Two looks, as on the mac: the panel furniture (labels, buttons, LCD, browser,
wave grids) uses the theme's colours and bold text, while the **menus and
message dialogs** use the mac's fixed dialog greys (`Dlg`: #2B2B2B box, #E6E6E6
text, regular weight, white-12 % separators) — those are native menus and
alerts on the mac and Windows, so a menu here must not change with the theme,
and its separators and borders must stay visible in every palette. The value
pick lists (effect / delay / chorus types, LFO shapes) are the mac's `TypeMenu`:
the theme's display gradient, one cell per value, the current one filled.

Behaviour follows the other editors. The UI size is **per instance** (kept in
the host session, like the theme), and the last size picked is where a new
instance starts — `windowsEditorWidth` in `settings.json`, shared with
`Linux_Build/`, so switching editors keeps the size. `Import…` takes a bank
folder (click it, then Import) or .sy1 / ZIP files and reports what landed and
what was left out on the LCD and in the browser header.

## Build

Root of the repo, after `git submodule update --init --recursive`:

```sh
./build_linux_cairo.sh              # builds + validates
./build_linux_cairo.sh --install    # ... and copies into ~/.vst3
```

The result is `Linux_Cairo/build/VST3/Release/OxoSynth2.vst3`. The script
wipes its build folder first (a build dir shared between machines caches the
other machine's absolute paths), runs the Steinberg validator on the bundle
(the same 47 checks as on macOS and Windows) and the dependency check.

Needs a Linux x64 desktop with a C++20 compiler (GCC 13+ or Clang 16+), CMake
3.25+, `pkg-config`, and the development packages for libxcb, libxcb-keysyms,
cairo, FreeType, fontconfig and zlib — on Debian/Ubuntu
`libxcb1-dev libxcb-keysyms1-dev libcairo2-dev libfreetype-dev libfontconfig1-dev zlib1g-dev`,
on Arch `libxcb xcb-keysyms cairo freetype2 fontconfig zlib`, on Fedora
`libxcb-devel xcb-util-keysyms-devel cairo-devel freetype-devel fontconfig-devel zlib-devel`.
No toolkit (GTK, Qt) and no Xlib: the window is xcb, the drawing cairo.

By hand:

```sh
cmake -S Linux_Cairo -B Linux_Cairo/build -DCMAKE_BUILD_TYPE=Release
cmake --build Linux_Cairo/build -j"$(nproc)"
Linux_Cairo/build/bin/Release/validator Linux_Cairo/build/VST3/Release/OxoSynth2.vst3
mkdir -p ~/.vst3 && cp -R Linux_Cairo/build/VST3/Release/OxoSynth2.vst3 ~/.vst3/
```

Plugin editors use X11 embedding, which on a Wayland session means XWayland —
the same path every Linux VST3 host uses.

## Test host

A minimal host (no DAW needed) opens the editor in an X11 window and pumps it
through the host's `Linux::IRunLoop`, the way a DAW does:

```sh
cmake -S Linux_Cairo -B Linux_Cairo/build -DOXO_HOST_TEST=ON
cmake --build Linux_Cairo/build --target oxo_editorhost OxoSynth2VST3 -j"$(nproc)"
HOME=$(mktemp -d) DISPLAY=:0 \
  Linux_Cairo/build/bin/Release/oxo_editorhost \
  Linux_Cairo/build/VST3/Release/OxoSynth2.vst3
```

`HOME=$(mktemp -d)` keeps your own patch library out of the test.
`HostTest/README.md` explains how to script clicks, keys and screenshots.

## Dependency contract

`tools/check_deps.sh <so>` fails on a new NEEDED library or a leaked symbol:

```sh
tools/check_deps.sh Linux_Cairo/build/VST3/Release/OxoSynth2.vst3/Contents/x86_64-linux/OxoSynth2.so
```

The plugin links libc, libm, libxcb, libxcb-keysyms, cairo, FreeType,
fontconfig and zlib (plus libpthread / libdl on glibc < 2.34, where they are
separate libraries); the C++ runtime is static, and only `GetPluginFactory`,
`ModuleEntry` and `ModuleExit` are exported (`vst3.map`).

## Files

- Settings and themes: `$XDG_CONFIG_HOME/Oxo Music/Oxo Synth2/` (default
  `~/.config/...`): `settings.json`, `themes.json`, `midi_mappings.json`.
  Shared with the other Linux port.
- Bank library: the desktop's Documents folder (`XDG_DOCUMENTS_DIR` in
  `user-dirs.dirs`, default `~/Documents`) / `Oxo Music / Oxo Synth2/`.
- Deleted banks and patches go to the XDG Trash (`~/.local/share/Trash`).
