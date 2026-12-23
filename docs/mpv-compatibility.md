# mpv compatibility

Oxbow Player comes in two forms. This page describes the plugin form unless noted: Oxbow runs as a C plugin inside mpv, mpv stays the playback engine and the process owner, and the plugin supplies the window and the interface. On Windows and X11/XWayland the video area is embedded through mpv's `wid`; on native Wayland and macOS, where there is no embeddable `wid`, it is rendered through mpv's render API instead. The standalone form bundles its own mpv core, reads its own configuration directory and has no safe mode.

**Requirements**:

- **Plugin form**: mpv 0.39 or later; Windows 10 (1809+) 64-bit; Linux with an X11 session, a Wayland session with XWayland, or native Wayland using the OpenGL renderer. macOS does not support the plugin form.
- **Standalone form**: Windows 10 (1809+) 64-bit, Linux and macOS; bundles its own mpv, Qt and MediaInfo. Android is not supported.

**Video renderer**: Windows and X11/XWayland embed through `wid` by default. Native Wayland and macOS have no embeddable `wid` and always use the OpenGL renderer; on Windows and X11/XWayland it can also be selected under **Settings → Video → Video Renderer**. The OpenGL renderer renders through mpv's render API, trades some performance and image quality against the `wid` path, and gives up hardware-decoding zero-copy.

## Supported mpv features

- **Playback**: everything mpv does — hardware decoding, filters, subtitle and audio tracks, caching, playlists, seeking — is left to mpv and works as usual on the `wid` path; under the OpenGL renderer the same features work through mpv's render API, apart from the hardware-decoding zero-copy noted above.
- **Configuration**: `mpv.conf`, profiles and command-line options apply normally, except for the window options and the plugin-set values listed below.
- **Keyboard bindings**: shortcuts in Oxbow's own table are handled by the plugin; every other key is handed back to mpv as a `keypress`, so `input.conf` and mpv's default key map keep working. While mpv's built-in console is open, or a uosc menu is open (`user-data/uosc/menu/type` holds a non-empty string), the plugin yields the keyboard entirely and forwards input, including IME text.
- **Mouse bindings**: with **Forward mouse events to mpv** enabled (off by default), mouse bindings in `input.conf` take effect in the video area; the plugin's built-in mouse actions are unavailable and its fullscreen overlays are hidden, and the mini window keeps handling the mouse itself.
- **Scripts**: other scripts keep running normally. With **Show mpv menu-data in the Tools menu** enabled (off by default), a script's `menu-data` menu is rendered into the Tools menu.
- **Observed properties**: `time-pos`, `duration`, `pause`, `volume`, `volume-max`, `mute`, `playlist-pos`, `playlist`, `idle-active`, `track-list`, `sub-delay`, `video-zoom` / `video-pan-x` / `video-pan-y`, `fullscreen`, `ontop`, the buffering flags `paused-for-cache` / `seeking` / `demuxer-cache-state/underrun`, and the keyboard-yield properties `user-data/mpv/console/open` / `user-data/uosc/menu/type` drive the interface; values written by scripts or IPC arrive through the same path. `metadata`, `file-format` and `chapter-list` are read when a file loads, and `input-bindings` and `menu-data` are read on demand. The interface writes back what its controls change: play/pause, playlist position, speed, volume, mute, track selection, `sub-delay`, `video-zoom` / `video-pan-x` / `video-pan-y`, `video-aspect-override`, loop mode, filters, `fullscreen` and `ontop`.
- **External control**: scripts and IPC clients can read and write `user-data/oxbow/mini-window` to query or toggle the mini-window state; `user-data/oxbow/version` mirrors the plugin version for `mp.observe_property` (the `oxbow-version` / `get-version` script messages are the authoritative interface — see [script interface](script-interface.md)). Any mpv property that controls playback or one of the observed properties above works through the same channels.
- **OSD**: in the default **mpv overlay** OSD mode, the plugin's own messages go through mpv's `osd-overlay` on dedicated channel ids (1001 for messages, 1002 for the buffering status), so they do not replace overlays owned by scripts. **Settings → Basic → OSD Mode** can also switch messages to `mpv show-text`, which shares mpv's text OSD and follows the user's `--osd-*` settings, or turn the plugin's OSD off; the buffering status keeps using its own `osd-overlay` channel whenever OSD is not off.
- **Subtitles**: mpv's `reset-on-next-file` is extended with `sub-delay`, so a subtitle offset does not leak into the next file; the generated-subtitle cache directory is appended to `sub-file-paths`.

## Unsupported mpv properties

The window belongs to the plugin, not to mpv, so mpv's window handling cannot take effect.

| Area | Properties | What happens |
| --- | --- | --- |
| Window state and geometry | `border`, `title-bar`, `window-maximized`, `window-minimized`, `window-scale`, `geometry`, `autofit`, `autofit-larger`, `autofit-smaller`, `screen`, `screen-name`, `fs-screen`, `fs-screen-name`, `keepaspect-window`, `snap-window`, `force-window-position`, `auto-window-resize`, `hidpi-window-scale`, `title`, `show-in-taskbar`, `window-dragging`, `focus-on`, `on-all-workspaces` | Writes succeed and read back, but the Qt window does not change. `title` is set by the plugin (it follows the playlist); mpv-side title changes do not touch it. |
| Video output backends | `vo`, `gpu-context` | With `wid` embedding, only backends that can render into a `wid` window work; on XWayland the plugin sets `gpu-context=x11egl` itself before the video output is created. With the OpenGL renderer, the plugin switches `vo` to `libmpv` and restores the original value if attach fails. |
| Encoder output | `o` | Encoding to a file conflicts with the GUI host and is not supported. |
| External window ownership | `wid` | If `wid` is already assigned (`>= 0`, including `0`) or the first `vo` entry is `libmpv` (another render-API host owns the output) when the plugin loads, the plugin steps aside before initialization. |
| Run-mode defaults | `idle`, `keep-open`, `force-window` | The plugin sets `idle=yes` and `keep-open=no` at startup, and `force-window=yes` once the video surface attaches: it stays alive when the playlist ends, advances on end of file, and keeps a video output for the idle canvas. |
| Input and drag-and-drop | `drag-and-drop`, `input-cursor`, `cursor-autohide`, `input-vo-keyboard` | Set to `no` at startup; on Linux, `input-x11-keyboard=no` is used when `input-vo-keyboard` is unavailable. The plugin handles input, the cursor and drag-and-drop itself. |
| External automation | scripts and IPC that drive the window | Playback control works; window position, size and state expectations do not, because those properties have no effect. |

`fullscreen` and `ontop` are exceptions among window options: both are observed bidirectionally, so writing them from a script or IPC really does enter fullscreen or change the window's topmost state. On native Wayland the compositor owns placement and stacking, so `ontop` is unavailable and a request to enable it is written back as `false`. Safe mode still treats a command-line `--fs` or `--ontop` as an external-automation signal, because the launch is asking for window behaviour to be driven from outside.

## Safe mode

Safe mode applies to the plugin form only; the standalone form does not load into an external mpv and has no safe mode. In the plugin form, safe mode is for the unsupported side above: instead of loading and presenting window values that do not reflect the real window, the plugin can step aside at startup and leave the whole instance to mpv.

- **Default**: off. Enable it with the **Safe Mode** checkbox at the end of **Settings → Basic** (hidden in the standalone form), or set `safeMode=true` in `oxbow.ini`.
- **Environment**: `OXBOW_SAFE_MODE=1` / `true` / `yes` / `on` enables it, `0` / `false` / `no` / `off` disables it for one launch (overriding the ini file), and `2` always keeps the plugin disabled. Empty or unrecognized values fall back to the ini setting.
- **When it yields**: the plugin returns without creating a window, writing options, registering protocols or starting any thread. mpv then runs natively. The only trace is the plugin log — no dialog, no OSD, no terminal output.
- **Recovery**: start once with `OXBOW_SAFE_MODE=0` to load the plugin and clear the checkbox, or edit `oxbow.ini`.

With safe mode on, the plugin steps aside if any of these is true:

1. The run is not a pseudo-GUI launch (`options/player-operation-mode` is not `pseudo-gui`), which covers a plain console launch.
2. A control option from the list below was given **on the command line** (judged by `option-info/<name>/set-from-commandline`; `mpv.conf` and profiles do not count).
3. `input-ipc-server` or `input-ipc-client` has a non-empty value, whatever its source.

**Options that make it yield**:

| Class | Options |
| --- | --- |
| Window state and geometry | `border`, `title-bar`, `fullscreen`, `ontop`, `window-maximized`, `window-minimized`, `window-scale`, `geometry`, `autofit`, `autofit-larger`, `autofit-smaller`, `screen`, `screen-name`, `fs-screen`, `fs-screen-name`, `keepaspect-window`, `snap-window`, `force-window-position`, `auto-window-resize`, `hidpi-window-scale`, `title`, `show-in-taskbar`, `window-dragging`, `focus-on`, `on-all-workspaces` |
| Control entrances and run modes | `input-ipc-server`, `input-ipc-client`, `scripts`, `idle`, `keep-open`, `force-window`, `o`, `vo`, `gpu-context`, `input-vo-keyboard` |

`fs` is a command-line alias of `fullscreen` and `script` is an alias of `scripts`; neither is listed separately. `wid` is not listed because an externally assigned `wid` already makes the plugin step aside. `vo` and `gpu-context` make the plugin yield when the command line gives them a concrete value other than `auto` (empty or unreadable values do not count); values from `mpv.conf` or profiles do not trigger safe mode.

Presentation-only options such as `cursor-autohide`, `taskbar-progress`, `osc`, `osd-level`, `osd-duration`, `screenshot-format` and `drag-and-drop` do not trigger safe mode: they only change how things look or behave locally, so the plugin never avoids them (some are still set by the plugin itself, as listed above).
