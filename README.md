# Thunar++ (`thunar_cpp_1.05`)

A lightweight, native C++17 / GTK3 file manager and desktop icon manager inspired by Thunar and PCManFM.

## Features

* **Desktop Mode (`-d` / `--desktop`):**
  * Turns `~/Desktop` into a full desktop icon layer (`GDK_WINDOW_TYPE_HINT_DESKTOP`) with cached Cairo surface wallpaper rendering across all views.
  * **Desktop Icons Submenu:** Switch between **Left Side (Windows Style)**, **Top Side (KDE Style)**, and **Right Side** icon placement, plus toggle **Computer**, **User Directory**, **Trash**, **Mounted Volumes**, and **Unmounted Volumes**.
  * **Desktop Properties Dialog:**
    * *Backgrounds:* Browse `/usr/share/backgrounds` (or any custom image) with **Center**, **Stretch**, and **Fit** display styles.
    * *Display:* Change monitor resolution (`xrandr`) with a **10-second confirmation & auto-revert** prompt and adjust UI/Font DPI.
    * *General Settings:* Show/hide desktop icons (`Computer`, `User Directory`, `Trash`, `Mounted Volumes`, `Unmounted Volumes`) and switch themes (**Windows 7 Aero Light**, **Windows 7 Aero Dark**, or **System Default**).
* **Views, Sorting & Tabs:**
  * **Icon View (`Ctrl+1`)**, **Details View (`Ctrl+2`)**, and **Compact List View (`Ctrl+3`)** with selection preservation and unified icon zoom (`Ctrl++`, `Ctrl+-`, `Ctrl+0`, `Ctrl+Scroll`).
  * **Sort By** context menu (**Name**, **Size**, **Date Modified**, **Date Created**, **Ascending Order**) in both File Manager and Desktop mode.
  * Multi-tab browsing, split dual-pane view (`F4`), breadcrumb/editable path bar (`Ctrl+L`), and Places/Devices/Network sidebar.
* **Search & Pattern Selection:**
  * Single-row centered search bar (`Ctrl+F`) with glob/substring matching, `Files` / `Folders` / `Recursive` toggles, and `Modified` / `Created` date filters (`After`, `Before`, `Exact`).
  * Select by Pattern (`Ctrl+S`) and Filter by Pattern (`Ctrl+K`).
* **File Operations & XFCE Integration:**
  * Asynchronous copy/move/delete/trash with conflict resolution, pause/resume/cancel, speed throttling, and single-level Undo (`Ctrl+Z`).
  * Bulk Rename (`F2` on multiple files), archive extract/compress (`7z`, `unzip`, `tar`), custom actions (`uca.xml`), `thunarx-3` plugin support, and zero-spawn startup config loading from `xfconf` XML / `~/.config/thunar-cpp/`.

---

## Dependencies (Ubuntu / Debian)

```bash
sudo apt update
sudo apt install -y build-essential pkg-config libgtk-3-dev libglib2.0-dev libthunarx-3-dev
```

*(Optional runtime tools: `gvfs` for `trash:///` and sidebar mounts, `x11-xserver-utils` (`xrandr`) for Display resolution/DPI switching, `p7zip-full` / `unzip` for archive actions.)*

---

## Build & Run

```bash
# Build stripped binary (thunar_cpp_1.05)
make -j"$(nproc)"

# Run File Manager
./thunar_cpp_1.05

# Run Desktop Icon & Wallpaper Manager
./thunar_cpp_1.05 -d

# Run Desktop Mode with a specific wallpaper
./thunar_cpp_1.05 -d --wallpaper=/usr/share/backgrounds/warty-final-ubuntu.png

# Clean build artifacts
make clean
```

---

## Command-Line Options

| Flag | Description |
| :--- | :--- |
| `-d`, `--desktop` | Launch in Desktop mode (`~/Desktop` icon & wallpaper manager) |
| `-w`, `--wallpaper <file>` | Set the wallpaper image when starting in Desktop mode |
| `-n`, `--new-window` | Open directories in a new window instead of reusing an existing instance |
| `-V`, `--version` | Print `Thunar++ 1.05` and exit |
| `-h`, `--help` | Show CLI usage |

---

## Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `Ctrl+1` / `Ctrl+2` / `Ctrl+3` | Switch to **Icon** / **Details** / **Compact** view |
| `Ctrl++` / `Ctrl+-` / `Ctrl+0` | Zoom in / Zoom out / Reset zoom (scales Icon, Details & Compact views) |
| `Ctrl+F` | Toggle centered search & date filter bar |
| `Ctrl+L` / `Alt+D` | Focus editable path bar |
| `Ctrl+T` / `Ctrl+W` | New tab / Close current tab |
| `F4` | Toggle dual-pane split view |
| `F2` | Rename file (or open Bulk Rename when multiple items are selected) |
| `Ctrl+H` | Toggle hidden files |
| `Ctrl+Z` | Undo last move, rename, or trash operation |
| `Delete` / `Shift+Delete` | Move to Trash / Permanently delete |

---

## Repository Structure

* `main.cpp` — Application lifecycle, window/desktop initialization, directory loading, view modes, zoom, search bar, and keyboard shortcuts.
* `context_menu.cpp` — File, folder, virtual desktop item (`Computer`, `Trash`), and background context menus (`Sort By`, `Desktop Icons`, `Desktop Properties`).
* `win7_theme.hpp` — Windows 7 (Aero Light / Aero Dark) and System Default GTK3 theme engine.
* `desktop_props.hpp` — 3-tab **Desktop Properties** dialog (`General Settings`, `Backgrounds`, and `Display` with 10-second resolution confirmation).
* `properties.cpp` — Single and multi-file Properties dialog (permissions, ownership, disk usage, emblems).
* `app_state.hpp` — Shared application, tab, cache, and desktop state definitions.
* `xfce_integration.hpp` — Fast startup config reader (`xfconf` XML + `settings.ini`), `uca.xml` custom actions, and Send To loader.
* `file_transfer.hpp` — Asynchronous copy/move/trash engine and Undo history.
* `recursive_search.hpp` — Background recursive directory search and date filtering.
* `bulk_rename.hpp` — Multi-file batch rename dialog.
* `uca_and_plugins_ui.hpp` — File Manager Settings dialog (plugins, custom actions, cache, and sidebar unmounted volumes toggle).
* `thunarx_host.hpp` / `thunarx_host.cpp` — `libthunarx-3` extension loader.
* `bookmarks_and_openwith.hpp` / `metadata.hpp` — GTK bookmarks, Open With chooser, and `statx` / XDG helpers.
* `Makefile` — Parallel LTO C++17 build producing `thunar_cpp_1.05`.
