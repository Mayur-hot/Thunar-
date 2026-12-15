## Thunar++ `v1.0.10`

### ✨ What's New in `v1.0.10`
* **Smart External/NTFS/USB Partition Delete Handling (`can_trash_path`):**
  * Automatically detects drives and partitions that do not support Freedesktop Trash (e.g., NTFS, FAT32, exFAT, and removable USB mounts) with `st_dev` caching and canonical parent-symlink resolution, prompting for **Permanent Delete** instead of silently copying across partitions, and updating the right-click menu to **Delete Permanently**.
* **Per-Folder & Per-View Scroll Position Memory:**
  * Preserves exact vertical scroll positions per directory and per view mode (`Icon`, `Details`, `Compact`) across Back/Forward navigation, LRU cache hits, and view switching (`Ctrl+1`/`2`/`3`) without cursor auto-scroll jumps.
* **Drag-Tab-Outside-to-New-Window & Split-Pane Polish:**
  * Dragging any tab outside the window (`create-window`) detaches it into a new Thunar++ window with weak-pointer lifecycle safety; clicking either split-pane tab bar immediately focuses that pane; and **Date Modified** stays populated across all view modes.
* **Directory Merge/Overwrite, Desktop Rename & Performance Optimizations:**
  * Propagates folder **Merge** choices to child files in `FileTransferManager`, preserves `(col, row)` coordinates in `desktop_grid.ini` on inline desktop rename, defers UTF-8 collation key generation until needed, and caches `uca.xml` selection `stat()`/MIME metadata across multi-item selections.

### ✨ Earlier in `v1.09`
* **Windows 7-Style Interactive Desktop Grid (`desktop_grid.hpp`):**
  * Wired `Win7DesktopGrid` into Desktop mode (`-d` / `--desktop`) with persistent per-icon `(col, row)` grid coordinates (`desktop_grid.ini`), free cell repositioning, rubber-band multi-select over icons, and live `~/Desktop` + volume auto-refresh.
  * **Visual Drag-and-Drop Grid Snap Guide & Desktop Sort:** Dragging icons over the desktop reveals a faint full-screen grid snap overlay with a highlighted drop slot (or green drop badge over folders, drives, and Trash); right-clicking the desktop -> **Refresh (`F5`)** or **Sort By** (automatically clearing the active sort checkmark when icons are dragged manually) (Name, Size, Date Modified, Ascending/Descending) cleanly sorts and packs icons onto the grid.
  * **Desktop Keyboard Navigation & Live OSD Toast:** Added full support for `Arrow` keys (`Shift+Arrow` multi-select), `Enter` to open, `F2` / slow double-click inline Rename, Bulk Rename, `Ctrl+Shift+N` New Folder, `Ctrl+A` Select All, `Ctrl+S` Select by Pattern, `Ctrl+C`/`Ctrl+X`/`Ctrl+V` Copy/Cut/Paste, `Ctrl+H` Hidden Files, `Ctrl++`/`-`/`0` Icon Zoom, `F5` Refresh, and `Delete`/`Shift+Delete` directly on the desktop grid with a semi-transparent Cairo OSD notification pill.
* **POSIX Sequential I/O (`POSIX_FADV_SEQUENTIAL`) & Zero-Allocation Hot Paths:**
  * Upgraded `FileTransferManager` (`file_transfer.hpp`) and Properties **Checksums** (`properties.cpp`) to raw POSIX `open()` + `posix_fadvise(POSIX_FADV_SEQUENTIAL)` for faster kernel read-ahead and lower CPU overhead.
  * Replaced locale-bound `::tolower` and `std::istringstream` shebang parsing in `main.cpp` with vectorizable ASCII case folding and zero-allocation `std::string_view` parsing, and skipped redundant thumbnail MD5 lookups beyond the initial viewport budget.
* **LeakSanitizer & Hardening Fixes:**
  * Fixed `GtkListStore` reference counting in recursive search results, upgraded Trash view/restore/empty to non-blocking local `Trash/files` + `.trashinfo` operations with preserved desktop icon coordinates, added natural filename collation sorting + 120 ms search debouncing, and eliminated widget teardown warnings.

---

## Features

* **Desktop Mode (`-d` / `--desktop`):**
  * Turns `~/Desktop` into a Windows 7-style interactive desktop icon grid (`GDK_WINDOW_TYPE_HINT_DESKTOP`) with persistent icon positions, live drag-and-drop grid snap guides, and cached wallpaper rendering (`Center`, `Stretch`, `Fit`).
  * **Interactive Desktop Volumes & DnD:** Double-click unmounted drives on the Desktop to mount and open them; right-click to **Mount**, **Unmount**, or **Eject**; drag-and-drop files onto `Trash`, mounted drives, and folders, or right-click -> **Sort By** to arrange icons.
  * **Desktop Properties Dialog:** *Backgrounds* (viewport-lazy threaded 4K wallpaper thumbnail decoder + `Center`/`Stretch`/`Fit`), *Display* (`xrandr` resolution with 10-second auto-revert + DPI), and *General Settings* (desktop icon toggles + **Windows 7 Aero Light**, **Windows 7 Aero Dark**, or **System Default** themes).
* **Views, Side Panel, Tabs & Split View:**
  * **Icon View (`Ctrl+1`)**, **Details View (`Ctrl+2`)**, and **Compact List View (`Ctrl+3`)** with per-folder View/Sort memory (`folder_prefs.ini`), scroll-dynamic `tumblerd` queuing and viewport-lazy thumbnail decoding and unified zoom (`Ctrl++`, `Ctrl+-`, `Ctrl+0`, `Ctrl+Scroll`).
  * **Places, Directory Tree & Preview Side Panels** (`Ctrl+E` to switch Places/Tree, `Ctrl+B` to show/hide left pane, `Ctrl+P` to toggle right Preview pane), multi-tab browsing with **Tab Pinning**, **Keyboard Tab Switching** (`Ctrl+Tab` / `Alt+1..9`), middle-click/right-click **Open in New Tab**, optional **Session Restore**, dual-pane split view (`F4`, `F5` Copy, `F6` Move), and overflow breadcrumbs with `Tab` auto-completion (`Ctrl+L`).
* **Search & Pattern Selection:**
  * Centered search bar (`Ctrl+F` / `F3`) with glob/substring matching, `Files`/`Folders`/`Recursive` toggles, and `Modified`/`Created` date filters (`After`, `Before`, `Exact`).
  * Select by Pattern (`Ctrl+S`), Filter by Pattern, and endpoint span selection (`<=>` / `Ctrl+Shift+Space`).
* **File Operations, Custom Actions & XFCE4 Integration:**
  * Asynchronous 128 KB POSIX sequential chunked copy/move/delete/trash with conflict resolution, pause/resume/cancel, debug speed throttling.
  * **Create New** submenu (`Folder...`, `Blank File...`, `~/Templates`), inline popover Rename (`F2` or slow double-click) and atomic two-phase Bulk Rename, archive extract/compress (`7z`, `unzip`, `tar`, `unrar`), `~/.config/Thunar/uca.xml` editor, `Send To` targets, native `thunarx-3` `.so` plugins, and one-click XFCE4 default file manager/desktop integration.

---

## Dependencies (Ubuntu / Debian)

    sudo apt update
    sudo apt install -y build-essential pkg-config libgtk-3-dev libglib2.0-dev libthunarx-3-dev

*(Optional runtime tools: `gvfs` for `trash:///` and sidebar/desktop volume mounting, `x11-xserver-utils` (`xrandr`) for Display resolution/DPI switching, `p7zip-full` / `unzip` for archive actions.)*

---

## Build, Install & Run

    # Fast parallel build (produces thunar_cpp_1.0.10)
    make

    # Size-optimized LTO release build (~415 KB stripped)
    make release

    # Build unstripped AddressSanitizer + UBSan debug binary (thunar_cpp_debug)
    make debug

    # Install system-wide to /usr/local/bin/thunar-cpp (or pass PREFIX=/usr)
    sudo make install

    # Run File Manager or Desktop Mode
    ./thunar_cpp_1.0.10
    ./thunar_cpp_1.0.10 -d --wallpaper=/usr/share/backgrounds/warty-final-ubuntu.png

---

## Command-Line Options

| Flag | Description |
| :--- | :--- |
| `-d`, `--desktop` | Launch in Desktop mode (`~/Desktop` icon & wallpaper manager) |
| `-w`, `--wallpaper <file>` | Set the wallpaper image when starting in Desktop mode |
| `-n`, `--new-window` | Open directories in a new window instead of reusing an existing instance |
| `-V`, `--version` | Print `Thunar++ 1.0.10` and exit |
| `-h`, `--help` | Show CLI usage |

---

## Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `F1` | Open **Help**, **Keyboard Shortcuts**, **Features** & **About** dialog |
| `Ctrl+1` / `Ctrl+2` / `Ctrl+3` | Switch to **Icon** / **Details** / **Compact** view |
| `Ctrl++` / `Ctrl+-` / `Ctrl+0` | Zoom in / Zoom out / Reset zoom (scales Icon, Details & Compact views) |
| `Ctrl+E` | Switch side panel between **Places** and **Directory Tree** |
| `Ctrl+B` | Show or hide the side panel |
| `Ctrl+F` / `F3` | Toggle centered search & date filter bar |
| `Ctrl+L` | Toggle editable location bar / breadcrumbs |
| `Ctrl+P` | Toggle right-side **File Preview** pane |
| `Ctrl+T` / `Ctrl+W` | New tab / Close current tab (Right-click tab to Pin) |
| `Ctrl+Tab` / `Alt+1..9` | Cycle tabs forward/backward or jump directly to tab 1–9 |
| `F4` | Toggle dual-pane split view (`F5` Copy / `F6` Move across panes) |
| `F2` (or slow double-click) | Inline rename file/folder (or open Bulk Rename when multiple items are selected) |
| `Ctrl+S` | Select by pattern |
| `Ctrl+Shift+Space` | Toggle selection span (`<=>`) between first and last selected items |
| `Ctrl+M` | Create symbolic link |
| `Ctrl+D` | Add current folder to GTK3 bookmarks |
| `Ctrl+H` | Toggle hidden files |
| `Delete` / `Shift+Delete` | Move to Trash / Permanently delete |

---

## Usage Examples

```bash
# Open the current directory in a new tab of an existing Thunar++ window
./thunar_cpp_1.0.10 .

# Open a specific folder in a brand-new window
./thunar_cpp_1.0.10 -n ~/Downloads

# Open a file's parent folder and highlight/select that file
./thunar_cpp_1.0.10 ~/Pictures/wallpaper.png

# Open the Trash view directly
./thunar_cpp_1.0.10 trash:///

# Launch Desktop Mode with a custom wallpaper (fit/stretch/center configurable in Desktop Properties)
./thunar_cpp_1.0.10 -d --wallpaper=/usr/share/backgrounds/warty-final-ubuntu.png
```

---

## Configuration & State Files

Thunar++ reads existing XFCE4 / GTK3 settings automatically and stores its own lightweight state under `~/.config/thunar-cpp/`:

| Path | Purpose |
| :--- | :--- |
| `~/.config/thunar-cpp/settings.ini` | Thunar++ preferences (window size, LRU cache limit, columns, toolbar order) |
| `~/.config/thunar-cpp/desktop.ini` | Desktop Mode wallpaper, scaling mode (`fit`/`stretch`/`center`), icon alignment, and Aero theme |
| `~/.config/thunar-cpp/desktop_grid.ini` | Persistent `(col, row)` grid coordinates for every desktop icon |
| `~/.config/thunar-cpp/folder_prefs.ini` | Per-folder View mode and Sort order overrides |
| `~/.config/thunar-cpp/session.ini` | Open and pinned tabs restored on startup (when enabled in Settings) |
| `~/.config/thunar-cpp/sendto.conf` | Custom **Send To** menu targets (`desktop_link`, `bluetooth`, `mail`, `folder`, `command`) |
| `~/.config/thunar-cpp/disabled_plugins.txt` | List of disabled `thunarx-3` `.so` extensions |
| `~/.config/Thunar/uca.xml` | Standard Thunar User Custom Actions XML (fully compatible with XFCE Thunar) |
| `~/.config/gtk-3.0/bookmarks` | Standard GTK3 sidebar bookmarks |

---

## Replacing Default XFCE4 File Manager & Desktop

You can switch between standard XFCE4 (`Thunar` / `xfdesktop`) and **Thunar++** at any time without uninstalling XFCE packages:

1. Open **Settings** (gear icon on the toolbar) -> **XFCE4 Integration**.
2. Toggle **Install Application Menu Launcher (`.desktop`)** to add Thunar++ to your application menu.
3. Toggle **Use Thunar++ as Default XFCE4 File Manager** to register `thunar-cpp.desktop` for `inode/directory` and `xfce4/helpers.rc`.
4. Toggle **Use Thunar++ as Default XFCE4 Desktop** to replace `xfdesktop` immediately and across XFCE4 logins (unchecking restores `xfdesktop`).
