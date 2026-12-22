<div align="center">

<img src="resources/icons/notepadlx-256.png" alt="NotePadLX" width="96">

# NotePadLX

**Notepad++, ported to Linux** — a native Qt 6 editor built from the Notepad++ sources.

[![Version](https://img.shields.io/badge/version-1.6-2563eb)](https://github.com/ClaudiuJitea/NotePadLX/releases)
[![CI](https://github.com/ClaudiuJitea/NotePadLX/actions/workflows/ci.yml/badge.svg)](https://github.com/ClaudiuJitea/NotePadLX/actions/workflows/ci.yml)
[![License: GPL v3](https://img.shields.io/badge/license-GPLv3-blue)](LICENSE)
[![Qt 6](https://img.shields.io/badge/Qt-6-41cd52?logo=qt&logoColor=white)](https://www.qt.io/)
[![Platform: Linux](https://img.shields.io/badge/platform-Linux-fcc624?logo=linux&logoColor=black)](#install)

<img src="docs/screenshots/main-dark.png" alt="NotePadLX with the Solarized theme and the function list" width="100%">

<img src="docs/screenshots/finder-dark.png" alt="Find in Files results" width="32%">
<img src="docs/screenshots/menu-dark.png" alt="The View menu" width="32%">
<img src="docs/screenshots/main-light-ui.png" alt="The light interface" width="32%">

</div>

NotePadLX **ports the Notepad++ code itself** rather than imitating it: the same Scintilla engine, the same
commands, and the same `config.xml`, `stylers.xml`, `shortcuts.xml` and `langs.xml` files. Your Notepad++
themes, user defined languages and macros work as they are.

## Features

- **Editing:** multi-selection, column mode, folding, auto-completion, smart highlighting, bookmarks, line tools
- **Languages and themes:** 80+ languages, User Defined Languages, all Notepad++ themes (Solarized dark by default)
- **Search:** Find / Replace / Mark, Find in Files, Find in Projects, the Finder panel, regular expressions
- **Panels:** Function List, Document Map, Document List, Folder as Workspace, Project Panels, Clipboard History
- **Automation:** macros, the Run menu with `$(FULL_CURRENT_PATH)`-style variables, the Shortcut Mapper
- **Tools:** Column Editor, MD5 / SHA-1 / SHA-256 / SHA-512, sessions, file monitoring, encodings, Wayland and X11
- **Plugins:** the Notepad++ plugin interface as Linux `.so` plugins, recompiled from source, and **Plugins Admin** to
  install, update and remove the 162 ported plugins from GitHub (ComparePlus, CSV Lint, JSON Tools, HEX-Editor, NppExec,
  DSpellCheck, XML Tools and more: [docs/PLUGINS.md](docs/PLUGINS.md))

## Install

Download from [Releases](https://github.com/ClaudiuJitea/NotePadLX/releases):

```sh
chmod +x NotePadLX-1.6-x86_64.AppImage && ./NotePadLX-1.6-x86_64.AppImage   # any distro, glibc 2.43+
sudo apt install ./notepadlx_1.6_amd64.deb                                   # Ubuntu 26.04 (Qt 6.10)
```

On older distributions, build from source. Settings live in `~/.config/notepadlx/`; to bring your Notepad++
setup over, copy the files from `%APPDATA%\Notepad++`. Set `NPLX_THEME=light` for a light interface.

## Build from source

```sh
sudo apt install build-essential cmake ninja-build qt6-base-dev qt6-5compat-dev qt6-svg-plugins libgl-dev
# Fedora: gcc-c++ cmake ninja-build qt6-qtbase-devel qt6-qt5compat-devel qt6-qtsvg mesa-libGL-devel

cmake -S . -B build -G Ninja && cmake --build build
build/src/notepadlx                       # run from the build tree
cd build && ctest                         # 19 test suites, every Notepad++ default key
packaging/build-packages.sh               # dist/: .deb and AppImage
```

All other dependencies (Scintilla, Lexilla, Boost.Regex, pugixml, json, uchardet) are in `third_party/`.

## Status

**1.6** — all phases of the port are done: core, main window, files and sessions, search (with Find in Finder),
languages and themes, panels, dialogs and tools with **Preferences**, printing, the tray icon, the interface
**translated, switched without a restart**, a **Linux plugin API** with **Plugins Admin**, and the AppImage and `.deb` packages, with
CI building and testing every push on Ubuntu. Windows-only features (PowerShell, registry, the WinGUp
updater) are removed.

## Contributing

Issues and pull requests are welcome. Port upstream code rather than rewriting it, mark Linux changes with
`// NPLX:`, and add a test for each ported feature.

## License

[GPL v3](LICENSE). A port of [Notepad++](https://notepad-plus-plus.org/) by Don HO and contributors, using
[Scintilla / Lexilla](https://www.scintilla.org/), Boost.Regex, pugixml, nlohmann/json and uchardet.
Not affiliated with the Notepad++ project.
