## Thunar++ `v1.08`

### ✨ What's New in `v1.08`
* **Windows 7 2D Desktop Icon Grid (`-d` / `--desktop`) (`desktop_grid.hpp`):**
  * Column-first Windows 7-style desktop layout with bottom horizontal overflow scrollbar, free `(col, row)` drag-and-drop grid placement persisted to `~/.config/thunar-cpp/desktop_grid.ini`, live glowing drop-slot & folder/Trash target guides, rubber-band multi-select, and Trash confirmation dialogs.
* **Unified Panes Toolbar Menu & Collapsible Preview Side Pane (`Ctrl+P`):**
  * Single **Panes** toolbar dropdown switches the left side panel between **Places**, **Directory Tree (`Ctrl+E`)**, or **Hidden (`Ctrl+B`)**, and toggles the persistent right-hand **File Preview Pane (`Ctrl+P`)** showing image thumbnails & resolution (PNG, JPG, BMP, SVG, GIF, WebP), UTF-8/ASCII text & code snippets (first 4 KB with line count & encoding), audio duration, and file metadata.
* **Location Bar `Tab` Auto-Completion (`Ctrl+L`) & Checksums Tab in Properties:**
  * Press **`Tab`** inside the editable location bar (`Ctrl+L`) for `~` expansion and directory auto-completion; open any file's **Properties -> Checksums** tab to compute `MD5`, `SHA-1`, and `SHA-256` hashes asynchronously.
* **Keyboard Tab Switching, 4-Line Icon Labels & Open Folder in New Tab:**
  * Cycle tabs with **`Ctrl+Tab`** / **`Ctrl+Shift+Tab`**, jump directly to tabs 1–9 with **`Alt+1`..`Alt+9`**, middle-click or right-click (**Open in New Tab**) any folder, and view up to 4 lines of filename text in Icon View.
* **Built-in Help, Shortcuts & About Dialog (`F1`):**
  * Added a **Help (`?`)** toolbar button (`F1`) with three tabs: **Keyboard Shortcuts**, **Features**, and **About & Author**.
* **Lean LTO Build & Zero-Exception Runtime (`Makefile` & `win7_theme.hpp`):**
  * Compiled with `-std=c++17 -fno-exceptions -fno-rtti`, `<charconv>` `std::from_chars`, `-Wl,--gc-sections,--as-needed,-O1`, automatic multi-core parallelism (`-j$(nproc)`), `-pipe`, auto-detected `ccache` / `mold` / `lld` linkers, and a size-optimized `make release` (`-Os -flto=auto`) target.
* **Split View, XFCE4 Desktop Replacement, Undo/Redo & Hardening Fixes:**
  * Fixed split/unsplit/re-split state (`F4`), XFCE4 Desktop replacement toggle (`thunar-cpp -d`), `Redo` semantics across `Copy`, `Move`, `Trash` (including GVFS relative `.trashinfo` paths), Single Rename, and Bulk Rename, POSIX `fdopendir`/`readdir` + `statx`/`openat` MIME sniffing, async `tumblerd` D-Bus registration, lifetime-safe `std::shared_ptr` Properties directory scanners, and 64-bit WAV chunk seek bounds in `metadata.hpp`.

---

## Dependencies (Ubuntu / Debian)

    sudo apt update
    sudo apt install -y build-essential pkg-config libgtk-3-dev libglib2.0-dev libthunarx-3-dev

*(Optional runtime tools: `gvfs` for `trash:///` and sidebar/desktop volume mounting, `x11-xserver-utils` (`xrandr`) for Display resolution/DPI switching, `p7zip-full` / `unzip` for archive actions.)*

---

## Build, Install & Run

    # Fast parallel build (produces thunar_cpp_1.08)
    make

    # Size-optimized LTO release build
    make release

    # Build unstripped AddressSanitizer + UBSan debug binary (thunar_cpp_debug)
    make debug

    # Install system-wide to /usr/local/bin/thunar-cpp (or pass PREFIX=/usr)
    sudo make install

    # Run File Manager or Desktop Mode
    ./thunar_cpp_1.08
    ./thunar_cpp_1.08 -d --wallpaper=/usr/share/backgrounds/warty-final-ubuntu.png

---

## Command-Line Options

| Flag | Description |
| :--- | :--- |
| `-d`, `--desktop` | Launch in Desktop mode (`~/Desktop` Windows 7 2D grid icon & wallpaper manager) |
| `-w`, `--wallpaper <file>` | Set the wallpaper image when starting in Desktop mode |
| `-n`, `--new-window` | Open directories in a new window instead of reusing an existing instance |
| `-V`, `--version` | Print `Thunar++ 1.08` and exit |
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
| `F2` | Rename file (or open Bulk Rename when multiple items are selected) |
| `Ctrl+S` | Select by pattern |
| `Ctrl+Shift+Space` | Toggle selection span (`⇄`) between first and last selected items |
| `Ctrl+M` | Create symbolic link |
| `Ctrl+D` | Add current folder to GTK3 bookmarks |
| `Ctrl+H` | Toggle hidden files |
| `Ctrl+Z` / `Ctrl+Y` (`Ctrl+Shift+Z`) | Undo / Redo Copy, Move, Trash, Single Rename, or Bulk Rename (10-level stack) |
| `Delete` / `Shift+Delete` | Move to Trash / Permanently delete |
