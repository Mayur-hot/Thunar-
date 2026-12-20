# Thunar++ (`thunarcpp`) Project Context (`v1.0.25`)

## Overview
- **Language / Toolkits:** C++17, GTK+ 3 (`gtk+-3.0`), GLib/GIO (`gio-2.0`), X11 (`x11`), `thunarx-3`, `zlib`.
- **Target Environment:** Linux X11 desktop sessions (primarily Ubuntu/Linux Mint with Openbox / Fluxbox / XFCE).
- **Binary:** `build/thunarcpp` (single-process architecture: `thunarcpp -d` hosts the desktop background window, taskbar panel, Start Menu, system tray, and all in-process file manager windows).

## Core Source Map
- `CMakeLists.txt` — Project build configuration (`VERSION 1.0.25`, `RelWithDebInfo`, `ccache`, `mold`/`lld`).
- `main.cpp` — Application entry point, CLI flags (`-d`, `--reload`, `-driveview`, `--wallpaper=`, `-panel=`), file manager window UI, tab management, directory population, preview pane orchestration, and desktop window setup.
- `app_state.hpp` — `AppState`, `TabState`, `AppConfig`, and shared UI widget pointers.
- `desktop_panel.hpp` / `desktop_panel.cpp` — X11 `_NET_WM_STRUT_PARTIAL` dock panel, Start Menu (`build_whisker_popover`), Favorites & virtual `hidden_apps`, `.desktop` action parsing, Quick Launch pins, EWMH window list (`New Window`, `Send to -> Desktop`), XEmbed system tray (`XWithdrawWindow` on teardown), 7-segment LED clock/battery, sysfs/procfs network monitor, PulseAudio/ALSA volume, backlight/xrandr brightness, Presentation Mode, Auto Sleep (`xset dpms`), and D-Bus `ScreenSaver`/`PowerManagement.Inhibit` listener.
- `desktop_grid.hpp` — `Win7DesktopGrid` desktop icon canvas (`tpp-desk-scroll`), rubber-band selection, wallpaper scaling (`fill`/`fit`/`stretch`/`tile`/`center`), and `Ctrl+Wheel` zoom.
- `desktop_props.hpp` — Desktop Properties dialog (Wallpaper, GTK/Openbox/Icon/Cursor themes, `gsettings color-scheme` & `xfconf` sync, DPI scaling, zero-fork `SIGUSR2` Openbox reconfigure).
- `media_preview.hpp` — `MpvPreviewPlayer` embedded `--wid` `mpv` player with IPC socket control, playlist cycling, and child-watch restoration when external `mpv` closes.
- `drive_view.hpp` — `computer:///` Drive View, partition filtering, Cairo pie charts, and 3-second `st_dev` `statvfs` cache.
- `file_transfer.hpp` — Multi-threaded Copy/Move/Delete engine using `copy_file_range()`, pause/resume, and conflict resolution.
- `archive_vfs.hpp` — Virtual filesystem browsing and extraction for `.zip`, `.tar.*`, `.7z`, `.rar`.
- `bulk_rename.hpp` / `properties.cpp` / `uca_and_plugins_ui.hpp` / `win7_theme.hpp` / `about_dialog.hpp` — Batch rename, file properties/EXIF/ID3 metadata, Custom Actions & `.desktop` installer, Win7/Win11 CSS theme engine, and About dialog.

## Configuration Files (`~/.config/thunar-cpp/`)
Managed by `DebouncedDiskFile` (in-memory dirty coalescing with 60s background flush + `SIGTERM`/`SIGINT` exit flush + content-diff `atomic_write_file()`):
- `settings.ini` — File manager preferences, view mode, sort order, preview/side pane flags.
- `session.ini` — Open tabs and window geometry.
- `folder_prefs.ini` — Per-directory view/sort overrides.
- `panel.ini` — Panel edge, size, Win7/Win11 style, `quick_apps`, `favorite_apps`, `hidden_apps`, `show_hidden_apps`, `show_battery_pct`, `auto_sleep_enabled`, `auto_sleep_mins`, `brightness_pct`, `volume_pct`, `touchpad_enabled`.
- `desktop.ini` & `desktop_grid.ini` — Wallpaper path/mode, theme/DPI/cursor settings, and saved desktop icon coordinates.

## Build & Live Reload Workflow
```bash
cmake --build build -j && ./build/thunarcpp --reload
```
- Never use `SIGKILL` (`kill -9`) unless hung; `SIGTERM` flushes `DebouncedDiskFile` and cleanly withdraws XEmbed tray icons so Openbox does not crash.
