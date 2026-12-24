# Oxbow Player

**English** · [简体中文](README.zh-CN.md)

> A desktop front end for mpv, Qt interface, focused on improving the everyday experience.

## Table of Contents

- [Oxbow Player](#oxbow-player)
  - [Table of Contents](#table-of-contents)
  - [Introduction](#introduction)
  - [Features](#features)
  - [Interface screenshots](#interface-screenshots)
  - [mpv compatibility](#mpv-compatibility)
  - [Installation](#installation)
    - [Prerequisites](#prerequisites)
    - [Standalone form](#standalone-form)
    - [Plugin form](#plugin-form)
  - [Installing optional AI features](#installing-optional-ai-features)
    - [Automatic installation (Windows only)](#automatic-installation-windows-only)
    - [Manual installation](#manual-installation)
  - [Uninstall](#uninstall)
  - [Building from source](#building-from-source)
    - [Requirements](#requirements)
    - [Configure and build](#configure-and-build)
    - [Build options](#build-options)
  - [Script interface](#script-interface)
  - [Why the name](#why-the-name)
  - [Acknowledgements](#acknowledgements)
  - [License](#license)

## Introduction

Oxbow Player is a desktop video player for Windows, Linux and macOS. The playback engine is [mpv](https://mpv.io/), the interface is built with Qt. It comes in two forms:

- **Standalone form**: bundles the mpv core, Qt and MediaInfo; download and extract or install, and it is ready to run. Supports Windows, Linux and macOS.
- **Plugin form**: runs as an mpv C plugin — place the plugin folder in mpv's scripts directory and from then on starting mpv gives you the player with its full interface. The plugin interface is stable, so Oxbow Player is not re-released for each mpv version and you can pair it with the latest mpv. Supports Windows and Linux.

Oxbow Player focuses on improving everyday use, with an interface that is **lean, efficient and unobtrusive** — no overlay-style interface, since anything covering the frame is a distraction while watching.

![Oxbow Player main window: multi-tab playlists and playback controls](docs/screenshots/en/main-window.png)

## Features

- **Multi-tab playlists**: each tab selects its own list source:
  - Static (hand-edited lists);
  - Local directory (bound to a folder, refreshed on demand to show the latest contents);
  - WebDAV (browse directories on a server);
  - External (m3u / txt live sources);
  - Jellyfin (browse media libraries);
  - Rclone Crypt (a folder encrypted by rclone's `crypt` backend — names and content are decrypted on the fly, read-only);
  - Script (a script supplies the items layer by layer, like any other persistent list).
- **Playback reporting**: report playback progress and pause/stop state to media servers. Currently supported:
  - Jellyfin — its Continue Watching row, watched marks and resume points update automatically as you play.
- **Resume memory**: each tab remembers the last played item and playback position, so you pick up where you left off next time.
- **Bookmarks & chapters**: bookmarks can be added with one click and, together with chapters, are marked on the seek bar — click to jump.
- **Hover thumbnails**: resting the cursor on the seek bar shows the frame at that moment. Supported for local files and Rclone Crypt; remote sources are not supported, as fetching a frame costs too much.
- **Mini window mode**: an always-on-top mini window with aspect-locked resizing and automatic edge snapping.
- **Navigator**: like Photoshop's navigator — a viewport rectangle shows what is currently visible; click to jump, drag to pan, scroll to zoom.
- **Subtitle browser**: browse the subtitle track in use — double-click a line to jump to it.
- **AI subtitle generation**: generate subtitles from the current audio track, with local speech recognition and optional line-by-line translation; results are cached automatically.
- **Filter editor**: add or remove audio / video filters one by one, taking effect immediately.
- **Volume curve**: the volume mapping can be switched to MPC-HC's quadratic curve instead of mpv's default cubic one, which raises the loudness at low volume levels.
- **mpv key bindings editor**: view and edit `input.conf` visually.
- **Screenshots**: copy to clipboard or save to file.
- **Custom tools**: put frequently used mpv commands in the menu bar; mpv script menus are supported too.
- **Taskbar progress and overlay icon** (Windows only): shows the current playback progress and state in the taskbar.

## Interface screenshots

|  |  |
| --- | --- |
| ![Navigator and seek-bar thumbnails](docs/screenshots/en/navigator-thumbnail.png) | ![Quick track switching](docs/screenshots/en/track-switch.png) |
| ![Settings and playlist configuration](docs/screenshots/en/settings.png) | ![mpv key bindings editor](docs/screenshots/en/key-bindings.png) |
| ![Subtitle browser](docs/screenshots/en/subtitle-browser.png) | ![AI subtitle generation](docs/screenshots/en/ai-subtitles.png) |

## mpv compatibility

The conventions below apply to the plugin form: Oxbow Player runs as a plugin inside mpv and has to coexist with other plugins while keeping mpv's own operating conventions intact. The standalone form bundles its own mpv core, reads only its own configuration directory (`mpv.conf`, `input.conf` and `scripts/` are not shared with system mpv), and has no safe mode.

- **It steps aside instead of fighting for the output window.** On load it checks whether the output is already owned — `wid` is assigned (by the user's `--wid` or because another plugin got there first) or `vo` is `libmpv` for a render-API host — and exits before any initialization, so the two never end up covering each other's output.
- **Keyboard events pass through.** Shortcuts Oxbow Player claims are handled by itself; every other key is handed back to mpv, so bindings in `input.conf` and mpv's default key map keep working. While mpv's built-in console or a uosc menu is open, the keyboard is handed to mpv entirely, including IME text.
- **Mouse events can pass through (off by default).** By default the mouse is handled entirely by Oxbow Player's interface; enable **Forward mouse events to mpv** in the settings to hand video-area mouse events back to mpv, so mouse bindings in `input.conf` take effect. Oxbow Player's built-in mouse actions and fullscreen overlays then step aside.
- **Script menus are supported (off by default).** Enable **Show mpv menu-data in the Tools menu** in the settings, and Oxbow Player reads mpv's `menu-data` property and renders the context menu a script provides into the **Tools** menu.
- **Safe mode (off by default).** When enabled, Oxbow Player stays out of the way if mpv is started in a shape the plugin cannot take over — a non-GUI run, command-line window, control or video-output options, or an IPC server. The `OXBOW_SAFE_MODE` environment variable overrides the setting at startup.

See [docs/mpv-compatibility.md](docs/mpv-compatibility.md) for the full list of mpv features and properties Oxbow Player supports, the window properties it cannot honor, and how safe mode affects loading.

## Installation

### Prerequisites

**System requirements**:

- Windows 10 (1809+) or later
- macOS and Linux have no specific requirements; tested only on Ubuntu 26.04, Arch Linux and macOS 26

You can also [build from source](#building-from-source), without the release package's OS version limits.

**Plugin form requirements**:

- Windows and Linux; macOS does not support the plugin form
- [mpv](https://mpv.io/) — 0.39 or later
- On Linux, the system Qt 6.8 or later runtime is required; enabling Rclone Crypt also requires the system libsodium and OpenSSL
- On Linux, media metadata enrichment depends on the system `libmediainfo`; without it that feature is unavailable and nothing else is affected

### Standalone form

Download the latest prebuilt package: <https://github.com/wzv5/oxbow-player/releases/latest>. Standalone packages by platform:

- **Windows**
  - Via [Scoop](https://scoop.sh):

    ```powershell
    scoop bucket add wzv5 https://github.com/wzv5/ScoopBucket
    scoop install wzv5/oxbow-player
    ```

    Configuration and optional dependencies stay in `$dir\portable_config`, persisted by Scoop across updates.
  - `oxbow-windows-x64-setup.exe`: installer. Configuration and optional dependencies go to `%LOCALAPPDATA%\oxbow-player`.
  - `oxbow-windows-x64-portable.7z`: portable package. Extract and run; configuration and optional dependencies stay in `portable_config\` inside the extracted folder. To register file associations, run `oxbow-register.bat` in that folder.
- **macOS**
  - `oxbow-macos-arm64.zip` (Apple silicon) and `oxbow-macos-x64.zip` (Intel): double-click to extract and you get `Oxbow Player.app`; drag it into Applications. The package is not notarized (ad-hoc signed), so Gatekeeper blocks the first launch once — right-click and choose Open, or click "Open Anyway". Configuration and optional dependencies go to `~/.config/oxbow-player/`.
- **Linux**
  - `oxbow-linux-x64.AppImage`: a single file; `chmod +x` and double-click or run directly. Requires glibc ≥ 2.43 (Ubuntu 26.04 or later); on other distributions [build from source](#building-from-source). Configuration and optional dependencies go to `$XDG_CONFIG_HOME/oxbow-player/` (default `~/.config/oxbow-player/`).

The standalone form takes its `oxbow.ini`, `mpv.conf`, `input.conf` and `scripts/` from its own configuration directory, independent of the system mpv configuration.

### Plugin form

The plugin is a folder placed under mpv's scripts directory, supported on Windows and Linux.

- **Windows**: download `oxbow-windows-x64-plugin.7z` and put the extracted `oxbow/` folder into mpv's scripts directory — `<mpv>/portable_config/scripts/oxbow/` for portable mpv, `%APPDATA%/mpv/scripts/oxbow/` for an installed one. The release package contains just the plugin file and the optional media library:

```text
scripts/oxbow/
├── main.dll        # the plugin — one file does it all
└── MediaInfo.dll   # optional, enables media metadata enrichment
```

- **Linux**: download `oxbow-linux-x64-plugin.tar.gz` (with the Rclone Crypt backend) or `oxbow-linux-x64-plugin-no-rclone-crypt.tar.gz` (without that backend, no libsodium / OpenSSL dependency), and put the extracted `oxbow/` folder into `~/.config/mpv/scripts/oxbow/` (or a `scripts/oxbow/` next to `mpv.conf`):

```text
~/.config/mpv/scripts/oxbow/
└── main.so         # the whole plugin is this file
```

## Installing optional AI features

AI subtitle generation uses FFmpeg, whisper.cpp, llama.cpp and models; these programs and models are not bundled with any form and are installed as needed.

### Automatic installation (Windows only)

Open the installer via **Help → Install Optional Dependencies…** and check the components you want.

![Optional dependency installer](docs/screenshots/en/dependency-installer.png)

### Manual installation

`ffmpeg`, `whisper-cli` and `llama-server` can be found on PATH; if they are not on PATH, place them in the ini directory (the folder containing `oxbow.ini`: `scripts/oxbow/` for the plugin form, the respective configuration directory for the standalone form, and `portable_config/` for the Windows portable package) using the layout below. Models always go under `model/`, and their file names must not be changed:

```text
<ini directory>/
├── ffmpeg.exe
├── whisper.cpp/
│   └── whisper-cli.exe        # plus the DLLs in the same folder
├── llama.cpp/
│   └── llama-server.exe       # plus the DLLs in the same folder
└── model/
    ├── ggml-large-v3-turbo.bin
    ├── ggml-silero-v6.2.0.bin
    └── Hy-MT3-1.8B-Q8_0.gguf
```

| Component | Location | Source |
| --- | --- | --- |
| FFmpeg | `ffmpeg.exe` | essentials build from [gyan.dev](https://www.gyan.dev/ffmpeg/builds/); take `bin/ffmpeg.exe` |
| whisper.cpp | `whisper.cpp/` | [releases](https://github.com/ggerganov/whisper.cpp/releases) |
| Whisper models | `model/ggml-large-v3-turbo.bin`, `model/ggml-silero-v6.2.0.bin` | [Hugging Face](https://huggingface.co/ggerganov/whisper.cpp) (main model), [Hugging Face](https://huggingface.co/ggml-org/whisper-vad) (VAD) |
| llama.cpp | `llama.cpp/` | [releases](https://github.com/ggml-org/llama.cpp/releases) |
| Hy-MT3 model | `model/Hy-MT3-1.8B-Q8_0.gguf` | [ModelScope](https://www.modelscope.cn/models/Tencent-Hunyuan/Hy-MT3-1.8B-GGUF), [Hugging Face](https://huggingface.co/tencent/Hy-MT3-1.8B-GGUF) |

- When translation is disabled or uses a custom endpoint, `llama.cpp/` and the Hy-MT3 model are not needed.
- With speech recognition switched to a custom command, whisper.cpp and the recognition models are not needed.
- FFmpeg can also be set explicitly under Settings → External Tools.
- Once everything is in place, open Play → Subtitle → Generate Subtitle from Audio…; the dialog self-checks and lists anything missing.

The table above uses Windows as the example; on Linux and macOS use the same directory layout and program names without the `.exe` suffix, with the programs coming from the system package manager or the corresponding official builds; model file names are unchanged.

## Uninstall

- **Standalone form**
  - Windows installer: uninstall from Settings → Apps or the Start menu; during uninstall you can choose to delete the configuration directory `%LOCALAPPDATA%\oxbow-player` as well.
  - Windows portable package: delete the extracted folder (configuration files are in `portable_config\` inside it). If file associations were registered, run `oxbow-unregister.bat` first.
  - Linux AppImage: delete the AppImage file; configuration files live in `$XDG_CONFIG_HOME/oxbow-player/` (default `~/.config/oxbow-player/`) — remove them manually if desired.
  - macOS: delete `Oxbow Player.app`; configuration files live in `~/.config/oxbow-player/` — remove them manually if desired.
- **Plugin form**: delete the `scripts/oxbow/` directory. All settings and bookmarks live in `oxbow.ini` inside it and go with it; nothing is written to the registry, nothing is changed system-wide, and mpv itself is unaffected.

## Building from source

### Requirements

- Any toolchain with C++23 support
- CMake
- Ninja
- Qt 6.8 or later
- Linux only: X11 development headers

Optional dependencies:

- libsodium (needed only by the Rclone Crypt backend): on Windows, unpack the official prebuilt package and pass its root directory as `-DLIBSODIUM_ROOT`; on Linux / macOS, install it from the system package manager
- OpenSSL (Linux / macOS only, needed only by the Rclone Crypt backend)
- libmediainfo (runtime only, not a build dependency): without it media metadata enrichment is unavailable

libsodium and OpenSSL are not needed with `-DOXBOW_WITH_RCLONE_CRYPT=OFF`.

### Configure and build

Windows:

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DQt6_ROOT="D:/Qt/6.12.1/msvc2022_64" -DLIBSODIUM_ROOT="D:/path/to/libsodium"
cmake --build build
```

- `Qt6_ROOT` points at your Qt installation.
- `LIBSODIUM_ROOT` (required on Windows while the Rclone Crypt backend is enabled) points at the root of the unpacked libsodium prebuilt package — it must contain `include/sodium.h` and `x64/<Debug|Release>/<v143>/<static|dynamic>/libsodium.lib`. With `-DOXBOW_WITH_RCLONE_CRYPT=OFF` this variable is not read at all.
- Build outputs:
  - `oxbow.exe` (standalone host)
  - `oxbow_console.com` (console version of the standalone host)
  - `oxbowcore.dll` (core)
  - `loader.dll` (loader for the plugin form)
  - `oxbowiconlib.dll` (file-association icon library, Windows only)
- Deployment for the plugin form depends on `OXBOW_STATIC`:
  - `OFF` (default): rename `loader.dll` to `main.dll`, copy `oxbowcore.dll` as it is, and copy the Qt runtime into the plugin folder as well.
  - `ON`: rename `oxbowcore.dll` to `main.dll` — that single file is all you need, no `loader.dll`.

Linux / macOS:

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

On Linux the build outputs are `oxbow` (standalone host) and `oxbowcore.so` (core). For the plugin form, rename `oxbowcore.so` to `main.so`.

On macOS the build output is `build/oxbow.app`; the self-contained package is assembled into `Oxbow Player.app` by `scripts/macos_bundle.py`.

### Build options

| Option | Default | Description |
| --- | --- | --- |
| `OXBOW_STATIC` | `OFF` | Link Qt and crypto dependencies (libsodium) statically. Smaller footprint, faster startup; recommended — requires a static Qt build and the static libsodium library. **Windows only.** Automatic deployment then ships a single `main.dll` (the core); the loader still gets built but is not deployed. |
| `OXBOW_WITH_RCLONE_CRYPT` | `ON` | Build the Rclone Crypt backend (the rclone `crypt` read-only folder provider). Set to `OFF` to drop it entirely: libsodium and OpenSSL are then not looked for at all and `LIBSODIUM_ROOT` is not needed. |
| `OXBOW_BUILD_TESTS` | `OFF` | Build the unit-test executables. |
| `MPV_BIN_DIR` | *(empty)* | Directory containing `mpv.exe`; enables automatic post-build deployment. **Windows only** — Linux builds artifacts only. |

## Script interface

Oxbow Player and scripts talk over mpv's own `script-message` channel. A script sends with `mp.commandv("script-message-to", "oxbow", ...)`, the plugin replies with `oxbow-<protocol>:<event>`. The following protocols are available:

- **script-action**: puts a script action on the control bar. A custom tool whose command is `@<id>` binds to that action; a click runs an mpv command or calls back the script, and the button icon, tooltip and the checked / disabled / hidden state are all maintained by the script at runtime.
- **context-menu**: the script hands over a JSON menu and the plugin pops it up at the cursor. Entries run mpv commands or call back the script, with submenus, separators, and checked and disabled entries.
- **script-playlist**: backs a playlist with a script. Create a Script list, bind a list id on its settings page, and the script that registered that id answers layer by layer with containers and items. It behaves like any other persistent list — sorting, resume, bookmarks and tab order all apply.

The mini window state has a public mirror too: the mpv property `user-data/oxbow/mini-window`. Read it to see whether the mini window is on; write a different boolean value to toggle it.

- Full documentation: [docs/script-interface.md](docs/script-interface.md)
- Example scripts:
  - [track-picker.lua](example/scripts/track-picker.lua)
  - [bilibili-popular.lua](example/scripts/bilibili-popular.lua)

## Why the name

This project was started purely to test Ox Alpha (GLM 5.3 Flash) — the test went so well that it simply grew into a player. The name keeps the ox: an *oxbow* is the U-shaped bow of an ox yoke, the part that fits around the ox's neck and connects its pulling power to the plow — mpv is the ox pulling the cart, and Oxbow Player is that yoke.

## Acknowledgements

- [mpv](https://mpv.io/) — the playback engine
- [Qt](https://www.qt.io/) — the application framework
- [MediaInfo](https://mediaarea.net/en/MediaInfo) — optional media metadata
- [libsodium](https://libsodium.org/) · [OpenSSL](https://www.openssl.org/) — cryptographic primitives for the Rclone Crypt backend
- [Google Material Symbols](https://fonts.google.com/icons) — the built-in icon font (Apache-2.0)

## License

[GNU General Public License v3.0 or later](LICENSE)