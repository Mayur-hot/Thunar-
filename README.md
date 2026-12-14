## Thunar++ `v1.07`

### ✨ New Features
* **10-Level Undo & Redo Stack (`Ctrl+Z` / `Ctrl+Y` / `Ctrl+Shift+Z`):**
  * Replaced the 30-level undo-only history with a bounded **10-level Undo and Redo** stack supporting Copy, Move, Trash, Single Rename, and Bulk Rename, plus a **Redo** option in the background context menu.
* **Breadcrumb & Desktop Icon Drag-and-Drop:**
  * Drag and drop files or folders directly onto parent breadcrumb segments in the path bar or onto Desktop icons (`Trash`, `Computer`, mounted drives, and folders).
* **Tab Pinning & Session Restore:**
  * Right-click any tab to **Pin Tab / Unpin Tab** (moving pinned tabs to the front of the tab bar and protecting them from accidental closes).
  * Added **Restore previous open tabs on startup** in **Settings -> XFCE4 Integration**, persisting open and pinned tabs in `~/.config/thunar-cpp/session.ini`.
* **Quick-Preview Popup (`Space`):**
  * Press **`Space`** on any selected item to open a lightweight quick-look dialog (`Space` or `Esc` closes) showing scaled images, the first 16 KB of text/code files, audio track durations, or folder item counts.

### 🔧 Build & Documentation
* Bumped release target and version string to `v1.07` (`thunar_cpp_1.07`).
* Updated `README.md` and `CONTEXT.md` with `v1.07` shortcuts, architecture notes, and configuration keys.

# Thunar++ (`thunar_cpp_1.06`)

A lightweight, native C++17 / GTK3 file manager and desktop icon manager inspired by Thunar and PCManFM.

## Features

* **Desktop Mode (`-d` / `--desktop`):**
  * Turns `~/Desktop` into a full desktop icon layer (`GDK_WINDOW_TYPE_HINT_DESKTOP`) with cached wallpaper rendering (`Center`, `Stretch`, `Fit`) across all views.
  * **Interactive Desktop Volumes:** Double-click unmounted drives on the Desktop to mount and open them; right-click unmounted drives to **Mount Volume** / **Mount and Open**, or right-click mounted drives to **Unmount Volume** / **Eject Volume**.
  * **Desktop Icons Submenu:** Switch between **Left Side (Windows Style)**, **Top Side (KDE Style)**, and **Right Side** icon placement, plus toggle **Computer**, **User Directory**, **Trash**, **Mounted Volumes**, and **Unmounted Volumes**.
  * **Desktop Properties Dialog:**
    * *Backgrounds:* Incremental non-blocking scan of `/usr/share/backgrounds` and `/usr/share/xfce4/backdrops` (or browse any custom image) with **Center**, **Stretch**, and **Fit** styles.
    * *Display:* Change monitor resolution (`xrandr`) with a **10-second confirmation & auto-revert** prompt and adjust UI/Font DPI.
    * *General Settings:* Show/hide desktop icons and switch themes (**Windows 7 Aero Light**, **Windows 7 Aero Dark**, or **System Default**).
* **Views, Sorting & Tabs:**
  * **Icon View (`Ctrl+1`)**, **Details View (`Ctrl+2`)**, and **Compact List View (`Ctrl+3`)** with selection preservation, viewport-lazy thumbnail decoding on scroll, and unified icon zoom (`Ctrl++`, `Ctrl+-`, `Ctrl+0`, `Ctrl+Scroll`).
  * **Sort By** context menu (**Name**, **Size**, **Date Modified**, **Date Created**, **Ascending Order**) in both File Manager and Desktop mode.
  * Multi-tab browsing, split dual-pane view (`F4`), breadcrumb/editable path bar (`Ctrl+L`), and Places/Devices/Network sidebar.
* **Search & Pattern Selection:**
  * Single-row centered search bar (`Ctrl+F`) with glob/substring matching, `Files` / `Folders` / `Recursive` toggles, and `Modified` / `Created` date filters (`After`, `Before`, `Exact`).
  * Select by Pattern (`Ctrl+S`), Filter by Pattern, and endpoint span selection (`<=>` / `Ctrl+Shift+Space`).
* **File Operations, Custom Actions & XFCE4 Integration:**
  * Asynchronous 128 KB chunked copy/move/delete/trash with conflict resolution, pause/resume/cancel, speed throttling, and 30-level Undo (`Ctrl+Z`) across Copy, Move, Trash, Single Rename, and Bulk Rename.
  * **Create New** context submenu supporting **Folder...** (`Ctrl+Shift+N`), **Blank File...**, and custom document templates from `~/Templates` (`XDG_TEMPLATES_DIR`).
  * Atomic two-phase Bulk Rename (`F2` on multiple files), archive extract/compress (`7z`, `unzip`, `tar`, `unrar`), full **Add / Edit / Delete** support for `~/.config/Thunar/uca.xml` custom actions, `Send To` targets, and native `thunarx-3` `.so` plugin support.
  * **XFCE4 Integration Checkboxes:** One-click toggles to install/remove the `.desktop` launcher & XFCE helper, set/restore **Thunar++** as the default XFCE4 file manager, or replace `xfdesktop` with **Thunar++ Desktop** at login.

---

## Dependencies (Ubuntu / Debian)

```bash
sudo apt update
sudo apt install -y build-essential pkg-config libgtk-3-dev libglib2.0-dev libthunarx-3-dev
```

*(Optional runtime tools: `gvfs` for `trash:///` and sidebar/desktop volume mounting, `x11-xserver-utils` (`xrandr`) for Display resolution/DPI switching, `p7zip-full` / `unzip` for archive actions.)*

---

## Build, Install & Run

```bash
# Build stripped release binary (thunar_cpp_1.06) with parallel LTO
make -j"\$(nproc)"

# Build unstripped AddressSanitizer + UBSan debug binary (thunar_cpp_debug)
make debug

# Install system-wide to /usr/local/bin/thunar-cpp (or pass PREFIX=/usr)
sudo make install

# Run File Manager
./thunar_cpp_1.06

# Run Desktop Icon & Wallpaper Manager
./thunar_cpp_1.06 -d

# Run Desktop Mode with a specific wallpaper
./thunar_cpp_1.06 -d --wallpaper=/usr/share/backgrounds/warty-final-ubuntu.png

# Clean build artifacts and dependency files
make clean
```

---

## Command-Line Options

| Flag | Description |
| :--- | :--- |
| `-d`, `--desktop` | Launch in Desktop mode (`~/Desktop` icon & wallpaper manager) |
| `-w`, `--wallpaper <file>` | Set the wallpaper image when starting in Desktop mode |
| `-n`, `--new-window` | Open directories in a new window instead of reusing an existing instance |
| `-V`, `--version` | Print `Thunar++ 1.06` and exit |
| `-h`, `--help` | Show CLI usage |

---

## Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `Ctrl+1` / `Ctrl+2` / `Ctrl+3` | Switch to **Icon** / **Details** / **Compact** view |
| `Ctrl++` / `Ctrl+-` / `Ctrl+0` | Zoom in / Zoom out / Reset zoom (scales Icon, Details & Compact views) |
| `Ctrl+F` / `F3` | Toggle centered search & date filter bar |
| `Ctrl+L` | Toggle editable location bar / breadcrumbs |
| `Ctrl+T` / `Ctrl+W` | New tab / Close current tab |
| `F4` | Toggle dual-pane split view (`F5` Copy / `F6` Move across panes) |
| `F2` | Rename file (or open Bulk Rename when multiple items are selected) |
| `Ctrl+S` | Select by pattern |
| `Ctrl+Shift+Space` | Toggle selection span (`<=>`) between first and last selected items |
| `Ctrl+M` | Create symbolic link |
| `Ctrl+D` | Add current folder to GTK3 bookmarks |
| `Ctrl+H` | Toggle hidden files |
| `Ctrl+Z` | Undo last Copy, Move, Trash, Single Rename, or Bulk Rename (30-level stack) |
| `Delete` / `Shift+Delete` | Move to Trash / Permanently delete |

---

## Repository Structure

* `main.cpp` — Application lifecycle, window/desktop initialization, `dir_fd`-relative `statx` directory loader, lazy viewport thumbnail decoding, view modes, zoom, search bar, and keyboard shortcuts.
* `context_menu.cpp` — File, folder, virtual desktop item (`Computer`, `Trash`, unmounted/mounted volumes), **Create New** submenu (`Folder`, `Blank File`, `Templates`), and background context menus.
* `win7_theme.hpp` — Windows 7 (Aero Light / Aero Dark) and System Default GTK3 CSS theme engine.
* `desktop_props.hpp` — 3-tab **Desktop Properties** dialog (`Backgrounds` with incremental async scanner, `Display` with 10-second `xrandr` confirmation, and `General Settings`).
* `properties.cpp` — Single and multi-file Properties dialog (live `chmod` permissions, ownership, async disk usage, media metadata, and `thunarx-3` property tabs).
* `app_state.hpp` — Shared application, tab, LRU cache, undo stack, and desktop state definitions.
* `xfce_integration.hpp` — Fast startup config reader (`settings.ini` + `xfconf` XML) and `xfce4-desktop` wallpaper helper.
* `file_transfer.hpp` — Asynchronous 128 KB chunked copy/move engine, conflict resolution, queue manager, and debug throttle.
* `recursive_search.hpp` — Lock-free generation-counter recursive directory search and `statx` birth-time filtering.
* `bulk_rename.hpp` — Collision-safe two-phase multi-file batch rename dialog with `ThunarxRenamer` plugin tabs.
* `uca_and_plugins_ui.hpp` — Tabbed Settings dialog (`Thunarx Plugins`, `Custom Actions` with Add/Edit/Delete, `Send To`, `XFCE4 Integration` state-synced checkboxes, and `Debug` speed throttle).
* `sendto.hpp` — Custom Send To targets (`desktop_link`, `bluetooth`, `mail`, `folder`, `command`) persisted in `~/.config/thunar-cpp/sendto.conf`.
* `thunarx_host.hpp` / `thunarx_host.cpp` — `GTypeModule` + `libthunarx-3` extension host.
* `bookmarks_and_openwith.hpp` / `metadata.hpp` — GTK3 bookmarks, Open With app chooser, and zero-dependency binary image/audio header parsers.
* `Makefile` — Parallel `-flto=auto` C++17 build with `-MMD -MP` header dependency tracking, `debug` sanitizer target, and `install`/`uninstall`.
