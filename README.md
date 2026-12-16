## Thunar++ `v1.0.12`

### ✨ What's New in `v1.0.12`
* **Windows 7 Drive & NTFS Partition View (`-driveview` / `computer:///`):**
  * Displays **`Linux /`** alongside Windows-style **`(C:)`, `(D:)`, `(E:)`...** NTFS partitions with used-space progress bars (turning red at ≥ 90%), right-click Mount/Unmount/Properties, and a Cairo used/free pie chart in the Preview Pane (`Ctrl+P`).
* **Dual-Pane Split View (`F4`) & `Alt+S` Pane Switcher:**
  * Preserves the active pane's tabs and any pinned tabs when closing Split View, keeps titlebar tab names and window titles synced, and adds `Alt+S` to jump focus between Pane 1 and Pane 2.
* **Stability, OverlayFS & Performance Hardening:**
  * Zero-fork `/run/udev/data` filesystem detection, O(1) `st_dev` mount-boundary and trash fast-paths, and real backing partition capacity detection on live/overlayfs boots.

### ✨ Previously in `v1.0.11`
* **Opera/Chromium-Style Titlebar-Mixed Tabs (`GtkHeaderBar`):**
  * Integrated browser-style tabs directly into the window titlebar with horizontal wheel scrolling, drag-to-reorder, middle-click close, right-click pin/close menu, file drag-and-drop onto tabs with 450ms hover-to-switch, and automatic dual tab-bar switching in Split View (`F4`).
* **Smart External/NTFS/USB Partition Delete Handling (`can_trash_path`):**
  * Automatically detects drives and partitions that do not support Freedesktop Trash (NTFS, FAT32, exFAT, USB mounts) with `st_dev` caching, prompting for **Permanent Delete** instead of copying across partitions.
* **Per-Folder & Per-View Scroll Position Memory & Split-Pane Session Restore:**
  * Preserves vertical scroll positions per directory and view mode (`Icon`, `Details`, `Compact`), restores open/pinned tabs across both primary and secondary split panes in `session.ini`, and caches `uca.xml` selection metadata.

---

## Features

* **Desktop Mode (`-d` / `--desktop`):** Windows 7-style interactive desktop icon grid (`~/Desktop`) with persistent `(col, row)` coordinates (`desktop_grid.ini`), live drag-and-drop grid snap guides, cached wallpapers (`Center`, `Stretch`, `Fit`), volume mount/eject, and **Desktop Properties** (*Backgrounds*, *Display* `xrandr` + 10s auto-revert, *General Settings* + Aero themes).
* **Views, Titlebar Tabs, Side Panel & Split View:** Icon (`Ctrl+1`), Details (`Ctrl+2`), and Compact (`Ctrl+3`) views with per-folder View/Sort memory (`folder_prefs.ini`), viewport-lazy `tumblerd` thumbnails, titlebar-mixed tabs (`Ctrl+T`, `Ctrl+W`, `Ctrl+Tab`, `Alt+1..9`), Places/Directory Tree (`Ctrl+E`/`Ctrl+B`), File Preview (`Ctrl+P`), and Dual-Pane Split View (`F4`, `F5` Copy, `F6` Move).
* **Search, File Operations & XFCE4 Integration:** Centered search bar (`Ctrl+F`/`F3`) with date filters, Select/Filter by Pattern, 128 KB POSIX sequential I/O (`POSIX_FADV_SEQUENTIAL`) Copy/Move engine, inline & atomic two-phase Bulk Rename, `~/.config/Thunar/uca.xml` editor, `Send To` targets, `thunarx-3` `.so` plugins, and one-click XFCE4 replacement.

---

## Dependencies (Ubuntu / Debian)

    sudo apt update
    sudo apt install -y cmake build-essential pkg-config libgtk-3-dev libglib2.0-dev libthunarx-3-dev

---

## Build, Install & Run (CMake)

    # Fast parallel Release build (-O2, produces build/thunar_cpp_1.0.12)
    cmake -B build && cmake --build build -j

    # Size-optimized LTO release build (-Os -flto=auto)
    cmake -B build-rel -DCMAKE_BUILD_TYPE=MinSizeRel && cmake --build build-rel -j

    # Unstripped AddressSanitizer + UBSan debug binary
    cmake -B build-dbg -DCMAKE_BUILD_TYPE=Debug && cmake --build build-dbg -j

    # Install system-wide to /usr/local/bin/thunar-cpp (or pass -DCMAKE_INSTALL_PREFIX=/usr)
    sudo cmake --install build

    # Build a size-optimized LTO .deb package for Ubuntu / Debian
    cmake -B build-deb -DCMAKE_BUILD_TYPE=MinSizeRel -DCMAKE_INSTALL_PREFIX=/usr
    cmake --build build-deb -j
    cpack --config build-deb/CPackConfig.cmake -B build-deb
    sudo apt install ./build-deb/thunar-cpp_*.deb

    # Run File Manager or Desktop Mode
    ./build/thunar_cpp_1.0.12
    ./build/thunar_cpp_1.0.12 -d --wallpaper=/usr/share/backgrounds/warty-final-ubuntu.png

---

## Command-Line Options

| Flag | Description |
| :--- | :--- |
| `-d`, `--desktop` | Launch in Desktop mode (`~/Desktop` icon & wallpaper manager) |
| `-w`, `--wallpaper <file>` | Set the wallpaper image when starting in Desktop mode |
| `-n`, `--new-window` | Open directories in a new window instead of reusing an existing instance |
| `-V`, `--version` | Print `Thunar++ 1.0.12` and exit |
| `-h`, `--help` | Show CLI usage |

---

## Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `F1` | Open **Help**, **Keyboard Shortcuts**, **Features** & **About** dialog |
| `Ctrl+1` / `Ctrl+2` / `Ctrl+3` | Switch to **Icon** / **Details** / **Compact** view |
| `Ctrl++` / `Ctrl+-` / `Ctrl+0` | Zoom in / Zoom out / Reset zoom (scales Icon, Details & Compact views) |
| `Ctrl+E` / `Ctrl+B` / `Ctrl+P` | Switch Places/Tree side panel / Show-hide side panel / Toggle File Preview pane |
| `Ctrl+F` / `F3` / `Ctrl+L` | Toggle search & date filter bar / Toggle editable location bar (`Tab` completion) |
| `Ctrl+T` / `Ctrl+W` / `Ctrl+Tab` | New tab / Close tab / Cycle tabs (`Alt+1..9` jumps directly to tab 1–9) |
| `F4` / `F5` / `F6` | Toggle dual-pane split view / Copy across panes (or Refresh) / Move across panes |
| `F2` / `Ctrl+S` / `Ctrl+Shift+Space` | Inline or Bulk Rename / Select by pattern / Toggle selection span (`<=>`) |
| `Ctrl+M` / `Ctrl+D` / `Ctrl+H` | Create symbolic link / Add bookmark / Toggle hidden files |
| `Delete` / `Shift+Delete` | Move to Trash / Permanently delete |

---

## Configuration & State Files

Thunar++ reads existing XFCE4 / GTK3 settings automatically and stores its state under `~/.config/thunar-cpp/`:

| Path | Purpose |
| :--- | :--- |
| `~/.config/thunar-cpp/settings.ini` | Window size, LRU cache limit, columns, and toolbar layout |
| `~/.config/thunar-cpp/desktop.ini` | Desktop Mode wallpaper, scaling mode (`fit`/`stretch`/`center`), icon alignment, and Aero theme |
| `~/.config/thunar-cpp/desktop_grid.ini` | Persistent `(col, row)` grid coordinates for every desktop icon |
| `~/.config/thunar-cpp/folder_prefs.ini` | Per-folder View mode and Sort order overrides |
| `~/.config/thunar-cpp/session.ini` | Open and pinned tabs (across both split panes) restored on startup |
| `~/.config/thunar-cpp/sendto.conf` | Custom **Send To** menu targets (`desktop_link`, `bluetooth`, `mail`, `folder`, `command`) |
| `~/.config/thunar-cpp/disabled_plugins.txt` | List of disabled `thunarx-3` `.so` extensions |
| `~/.config/Thunar/uca.xml` | Standard Thunar User Custom Actions XML (compatible with XFCE Thunar) |
| `~/.config/gtk-3.0/bookmarks` | Standard GTK3 sidebar bookmarks |

---

## Replacing Default XFCE4 File Manager & Desktop

1. Open **Settings** (gear icon on the toolbar) -> **XFCE4 Integration**.
2. Toggle **Install Application Menu Launcher (`.desktop`)** to add Thunar++ to your application menu.
3. Toggle **Use Thunar++ as Default XFCE4 File Manager** to register `thunar-cpp.desktop` for `inode/directory` and `xfce4/helpers.rc`.
4. Toggle **Use Thunar++ as Default XFCE4 Desktop** to replace `xfdesktop` immediately and across XFCE4 logins.
