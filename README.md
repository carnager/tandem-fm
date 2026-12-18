# <img src="data/tandem-fm.svg" alt="Tandem logo" width="64" height="64" align="absmiddle"> Tandem

<img src="data/tandem-owl.jpg" alt="Tandem's mascot: an owl with one blue and one orange eye, like the two panels." width="150" align="right">

A two-panel file manager for Linux that you can run from the keyboard.

If you grew up with Total Commander, the keys will feel familiar: F5 copies,
F6 moves, Tab switches sides. Tandem is written in C++ with Qt 6, does its
copying in the background, and talks to SFTP and SMB servers on its own.

![Tandem with wallpapers in the left panel, the Tandem source folder in the right, and a preview of the selected image on the right.](docs/screenshots/overview.png)

## What's in it

- Tabs, bookmarks on letter keys, quick search, filter as you type, and a
  jump list of every folder you've been to
- Copy, move and delete in the background, with queues, pause and undo
- SFTP (jump hosts included) and SMB built in, other protocols through GVfs
- Archives you can open like folders and update
- A viewer and previews for text, images, PDF, Markdown, DOCX, ODT, XLSX, ODS, PPTX, ODP, video and music
- Batch rename with a live preview, folder sync, duplicate finder, disk usage,
  checksums, permissions and ACLs
- Themes, rebindable keys, optional vim-style keys, and [plugins](docs/plugins.md)
- A small [pick window](docs/other-apps.md) for dragging files into other apps,
  which can also act as their open and save dialog

It runs on Linux. There's an experimental [macOS build](packaging/macos/README.md).
The interface is in English and German.

## Install

On Arch, build the package from this repository:

```sh
git clone https://github.com/carnager/tandem-fm.git
cd tandem-fm/packaging/arch
makepkg -si
```

Anywhere else, [build from source](#build-from-source).

## First steps

| Key | What it does |
| --- | --- |
| Tab | Switch panels |
| Enter / Backspace | Open / go up |
| Space or Insert | Mark a file |
| F3 / F4 | View / edit |
| F5 / F6 | Copy / move to the other panel |
| F7 / F8 | New folder / move to trash |
| F2 | Rename |
| Ctrl+F | Filter the folder |
| Alt+F7 | Search file contents, including text in DOCX, ODT, XLSX, ODS, PPTX and ODP files |
| Ctrl+J | Jump to a folder you've visited |
| Ctrl+Shift+P | Command palette |

F1 lists every key. Ctrl+, opens the settings, where you can change them.

XLSX and ODS previews have a read-only grid and tabs for switching sheets.
Formulas show their last saved results. Tandem does not recalculate them.

PPTX and ODP previews show slide text and embedded pictures. Use the arrow
keys to move between slides. Slide layouts are approximate.

For DOCX and ODT, F3 shows a continuous sheet with the document’s margins.
Use W to fit the window width, + and − to zoom, and 0 to reset. The preview
panel wraps text to fit its width. F7 searches rendered text. Click a note
reference to jump to the notes at the end, then click its label to return.
Tandem shows header and footer text once and marks explicit page breaks.
Fonts depend on what’s installed, and automatic pagination can differ from
your office application.

For older DOC, XLS and PPT files, F3 and the preview panel use optional
converters. Open a file to copy the suggested command, run it in a terminal
and choose **Retry**. Tandem prefers uv and falls back to pipx. It never
installs anything itself.

| Format | Install with uv | Install with pipx |
| --- | --- | --- |
| DOC | `uv tool install msdoc2docx` | `pipx install msdoc2docx` |
| XLS | `uv tool install msxls2xlsx` | `pipx install msxls2xlsx` |
| PPT | `uv tool install ppt2pptx` | `pipx install ppt2pptx` |

Alt+F7 also uses installed converters and skips formats without one.
Tandem removes the temporary converted file after reading it.

## Build from source

You need a C++20 compiler, CMake 3.24+, Ninja, Qt 6.5+ (Core, Gui, Widgets,
Pdf, Test), libarchive 3.3+ and toml++.

```sh
git clone https://github.com/carnager/tandem-fm.git
cd tandem-fm
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/tandem-fm
```

These are picked up when installed, and switch on more features:

| Library | For |
| --- | --- |
| libssh 0.11+ | SFTP |
| libsmbclient | SMB |
| fuse3 | Opening server files in other apps without downloading them first |
| GIO (GVfs at runtime) | Other network locations and devices |
| libsecret | Passwords in the desktop keyring |
| libacl | ACL editing |
| KSyntaxHighlighting | Syntax colours in the viewer |
| Qt Multimedia | Video and music playback |
| wayland-client, wayland-scanner | Focus for programs started from Tandem on Wayland |
| Qt Linguist tools | Translations |

At runtime, `fd`, `rg` and `ffmpeg` make search and previews faster and
better, and a diff tool like `meld` is used to compare files. Image format
plugins (`qt6-imageformats`, `kimageformats`) add WebP, AVIF, HEIC, JPEG XL,
camera RAW and more to the viewer.

`sudo cmake --install build` installs it; `ctest --test-dir build` runs the tests.

## More

- [Settings and keys](docs/configuration.md)
- [Themes](docs/themes.md)
- [Plugins](docs/plugins.md)
- [Tandem with other apps](docs/other-apps.md)
- [Contributing](CONTRIBUTING.md)

Licensed under [GPL-3.0-or-later](LICENSE).
