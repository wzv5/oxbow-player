# Changelog

## [0.1.10] - 2026-12-31

### Added

- **Playlist multi-select**: several items can now be selected and acted on together.
- **Move playlist items**: a new **Move** submenu in the playlist context menu.
- **Windows media controls**: the standalone edition now shows Oxbow Player's name and icon in the Windows media controls once it has registered with the system.

### Changed

- Previous and Next are no longer greyed out at either end of the playlist; pressing them at either end does nothing.
- macOS builds are disabled by default in CI, so release and nightly builds no longer ship macOS packages unless the macOS build switch is enabled.

### Fixed

- The player no longer crashes on exit when using the OpenGL renderer on Windows.
- Closing a resized window no longer leaves a ghosting artifact.
- When unregistration is run as administrator, it now removes entries and shortcuts for both all users and the current user; otherwise it warns about any machine-wide entries that remain.
- The file association scripts now wait for the operation to finish and show progress and error details in the console.
- When a list is created, cleared, sorted or reordered while a background load started from the Open dialog is still in progress, a rare race condition no longer leaves the list half-created or stops playback without removing the items.
- Chapter markers now stay in place after moving items in the play queue or removing items before the currently playing one.

## [0.1.9] - 2026-12-23

### Added

- **Multiple Open**: a new option under **Settings → Basic** for files opened from outside the player in the running instance: open a new window, replace the default list and play, or add to the default list.
- Double-clicking the title bar in fullscreen now exits fullscreen.
- When a uosc menu is open, keyboard input is handed back to mpv so menu search and navigation work again.

### Changed

- Playback-state tracking now updates on a coarse heartbeat, and the subtitle browser no longer recomputes rows while hidden, cutting background work during playback.
- On macOS, control bar buttons and the mute button are drawn with the native style again.
- Settings forms now have the same layout on all platforms: labels are left-aligned, the form is top-left aligned, and fields fill the available width.

### Fixed

- The fullscreen title bar keeps active colors for its text, buttons and background instead of looking inactive.
- Theme icons that rasterize as fully transparent (such as elementary symbolic icons) fall back to the built-in glyphs, so title bar control buttons no longer appear blank.
- Checked-state icons now pick their foreground from the real button background, keeping them readable on light Fusion palettes.

## [0.1.8] - 2026-12-18

### Added

- **Standalone edition**: Oxbow Player now comes as a standalone player that bundles its own mpv engine, Qt and MediaInfo — no separate mpv installation is needed. It keeps its own configuration files.
- **macOS support**: Oxbow Player now runs on macOS (Apple silicon and Intel) in the standalone form.
- **Windows file associations**: the standalone edition can register audio and video file types, with matching file-type icons.
- **Command-line `--`**: files whose names start with `-` or `--` can be opened by placing `--` before them.

### Changed

- **AI subtitle generation**: the built-in translation model is now Hy-MT3.
- In normal window mode, resizing the window (on video change or zoom) now keeps its center point instead of the top-left corner.

### Fixed

- Arrow keys work as seek shortcuts again when a playlist has focus; on the tab bar they switch tabs.
- Fixed some issues when switching between window modes.
- The optional dependency installer no longer skips two steps from a single checkbox click.

## [0.1.7] - 2026-12-02

### Added

- **OpenGL video renderer**: a second video path on top of mpv's render API, for platforms that cannot embed the video surface as a native window. It trades some performance and image quality against the window-embedding path, and gives up hardware-decoding zero-copy.
- **Native Wayland support**: the plugin now runs natively on Wayland instead of going through XWayland. Native Wayland needs the OpenGL renderer, and always-on-top is unavailable there because the compositor owns window placement and stacking.
- **Mini mode and fullscreen** now switch directly between each other, and leaving either one returns to the state you were in before entering it.

### Fixed

- Dropping a folder onto a playlist now expands it into its media files instead of adding a single folder entry.
- Chapter markers now line up with the playback position instead of drifting along the track as playback advances.
- Opening a layer in a list with hundreds of folders no longer causes a visible pause.
- The script-list ID field keeps a usable width under the Breeze style on KDE Plasma instead of collapsing to the width of its arrow.
- Folder paths chosen in the rclone crypt and external-list settings are now inserted with the native path separator.

## [0.1.6] - 2026-11-23

### Added

- **Script lists**: a playlist can now be backed by a script. Create one like any other list, bind a list id on its settings page, and the script that registered that id answers layer by layer with containers and items. The list is an ordinary persistent list — sorting, resume, bookmarks, tab order, renaming, duplicating and deleting all apply — and content is fetched when a layer opens or on a manual refresh. See [script interface](docs/script-interface.md).
- **Action id completion** in the custom tool editor: typing `@` in the command field lists the actions the plugin currently has, and picking one writes the full `@id` binding.

### Fixed

- The plugin no longer crashes on KDE Plasma with the Breeze style.
- Dragging and resizing the window work again in plain X11 sessions.
- Item metadata is kept on every source: local paths without MediaInfo, WebDAV, Jellyfin, rclone crypt and unknown-scheme entries no longer drop the values already at hand.

## [0.1.5] - 2026-11-21

### Added

- **Script interface**: scripts can put an action on the control bar, with command, callback, icon, tooltip and checked / disabled / hidden state kept up to date at runtime (`script-action`, bound from a tool via `@<id>`), and can ask the plugin to pop up a menu at the cursor with submenus, separators and per-entry commands or callbacks (`context-menu`). See [script interface](docs/script-interface.md).
- **Custom tools on the control bar**, with side and icon settings in the tool editor.
- **Icon browser** for custom tool icons, with ligature-name completion and validation.

### Changed

- Built-in icons now use Material Symbols Rounded ligatures; the bundled SVG assets and the Qt SVG dependency are gone.
- Time formatting is unified across the interface, and the control bar clock keeps a fixed width instead of squeezing the buttons.
- Playlist and provider settings pages are left-aligned across both columns; rclone crypt options follow the filename-encryption mode.
- The custom tool editor drops its unused note field.

### Fixed

- Safe mode no longer skips loading on mpv versions before 0.42.0.
- Switching to another item in the same playlist no longer rebuilds the queue: no flicker, and playback starts sooner.

## [0.1.4] - 2026-11-16

### Added

- **Safe mode**: a new option under **Settings → Basic**. When enabled, the plugin stays out of the way if mpv is started in a shape the plugin cannot take over. The `OXBOW_SAFE_MODE` environment variable overrides the setting at startup; a value of `2` always keeps the plugin disabled. See [mpv compatibility](docs/mpv-compatibility.md#safe-mode) for the trigger conditions and the full avoid list.
- **Always on top** in the View menu, mirrored with mpv's `ontop` property; entering fullscreen or mini mode keeps its own stacking and the change is echoed in the OSD.
- **Mini-window state as a public property**: the plugin publishes `user-data/oxbow/mini-window`, so scripts and IPC clients can read the mini state and toggle it; the published value always follows the real window.

### Fixed

- The video area no longer jumps several times when entering or leaving fullscreen or mini mode, or when showing or hiding the playlist.
- `Ctrl+-` and `Alt+-` are no longer rejected as invalid key names, and no longer break conflict detection in the shortcut dialog.

## [0.1.3] - 2026-11-13

### Added

- **Forward mouse events to mpv**: a new option under **Settings → Basic**; when enabled, mouse bindings in `input.conf` take effect in the video area.

### Changed

- **Custom-drawn frameless window**: appearance is now consistent across platforms, and a menu button appears to the left of the minimize button when the menu bar is hidden.
- **mpv key bindings**: bindings can now be assigned to mouse buttons, and the key field supports autocompletion.

### Fixed

- The window no longer flickers when entering or leaving fullscreen.
- Left-clicking the video area to dismiss the plugin's own context menu no longer toggles playback.

## [0.1.2] - 2026-11-08

### Added

- **Buffering status overlay** — during initial buffering and after seeks, the video area now shows buffering progress and read speed in the lower-left corner; the overlay clears when playback resumes.
- **Show mpv menu-data in the Tools menu** — a new option under **Settings → Basic** that controls whether mpv's `menu-data` section is shown in the Tools menu.

### Changed

- The mpv `menu-data` section is now hidden by default, so mpv 0.42's built-in menu no longer fills the Tools menu. Enable the new option to show mpv's built-in menu or menus supplied by scripts; the change applies the next time the menu opens.

## [0.1.1] - 2026-11-06

### Added

- **Check for updates** — compares the running version with the latest GitHub release. The automatic check runs at startup according to the configured interval and only prompts when a newer version exists; the manual check always opens the result dialog.
- **Project homepage link** in the About dialog.

### Changed

- Left-clicking a slider's track now jumps to that position, regardless of the active interface style.
- The default remote request timeout was raised from 5 to 10 seconds to reduce GitHub API timeouts on slow networks.

### Fixed

- Subtitle browser table headers are now translated.

## [0.1.0] - 2026-11-03

- Initial release.
