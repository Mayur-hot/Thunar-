## Thunar++ `v1.08`

### ✨ What's New in `v1.08`
* **Collapsible Preview Side Pane (`Ctrl+P`):**
  * Press **`Ctrl+P`** (or click the **Preview** toolbar button) to toggle a fixed-width right-hand preview pane showing image thumbnails & resolution, UTF-8 text/code snippets (first 4 KB), audio duration, and file metadata.
* **Location Bar `Tab` Auto-Completion (`Ctrl+L`) & Checksums Tab in Properties:**
  * Press **`Tab`** inside the editable location bar (`Ctrl+L`) for `~` expansion and directory auto-completion; open any file's **Properties -> Checksums** tab to compute `MD5`, `SHA-1`, and `SHA-256` hashes asynchronously.
* **Keyboard Tab Switching & Open Folder in New Tab:**
  * Cycle tabs with **`Ctrl+Tab`** / **`Ctrl+Shift+Tab`**, jump directly to tabs 1–9 with **`Alt+1`..`Alt+9`**, and middle-click or right-click (**Open in New Tab**) any folder to open it in a new tab.
* **Directory Tree Side Panel (`Ctrl+E`) & Side Panel Toggle (`Ctrl+B`):**
  * Press **`Ctrl+E`** to switch the left side panel between **Places** and a lazy-loaded **Directory Tree** (with automatic expansion/selection sync and drag-and-drop onto tree folders).
  * Press **`Ctrl+B`** to show or hide the side panel, persisted to **`xfconf`** (`/last-side-pane`) first with **`settings.ini`** fallback.
* **Built-in Help, Shortcuts & About Dialog (`F1`):**
  * Added a **Help (`?`)** toolbar button (`F1`) with three tabs: **Keyboard Shortcuts**, **Features**, and **About & Author**.
* **Lean ~410 KB LTO Build & Zero-Exception Runtime (`Makefile` & `win7_theme.hpp`):**
  * Compiled with `-std=c++17 -fno-exceptions -fno-rtti`, `<charconv>` `std::from_chars`, `-Wl,--gc-sections,--as-needed,-O1`, automatic multi-core parallelism (`-j$(nproc)`), `-pipe`, auto-detected `ccache` / `mold` / `lld` linkers, and a size-optimized `make release` (`-Os -flto=auto`) target.
* **Split View, XFCE4 Desktop Replacement, Undo/Redo & Hardening Fixes:**
  * Fixed split/unsplit/re-split state (`F4`) so closing split view tears down hidden secondary tabs cleanly and collapsing the left pane transfers tabs cleanly.
  * Fixed the XFCE4 Desktop replacement toggle so `thunar-cpp -d` launches reliably after stopping `xfdesktop`.
  * Fixed `Redo` semantics across `Copy`, `Move`, `Trash` (including GVFS relative `.trashinfo` paths), Single Rename, and Bulk Rename, added POSIX `fdopendir`/`readdir` + `statx`/`openat` MIME sniffing, async `tumblerd` D-Bus registration, lifetime-safe `std::shared_ptr` Properties directory scanners, `ThunarxHost` destructor cleanup, and 64-bit WAV chunk seek bounds in `metadata.hpp`.

---

## Features

* **Desktop Mode (`-d` / `--desktop`):**
  * Turns `~/Desktop` into a full desktop icon layer (`GDK_WINDOW_TYPE_HINT_DESKTOP`) with cached wallpaper rendering (`Center`, `Stretch`, `Fit`).
  * **Interactive Desktop Volumes & DnD:** Double-click unmounted drives on the Desktop to mount and open them; right-click to **Mount**, **Unmount**, or **Eject**; drag-and-drop files onto `Trash`, mounted drives, and folders.
  * **Desktop Properties Dialog:** *Backgrounds* (incremental async scanner up to 500 wallpapers + `Center`/`Stretch`/`Fit`), *Display* (`xrandr` resolution with 10-second auto-revert + DPI), and *General Settings* (desktop icon toggles + **Windows 7 Aero Light**, **Windows 7 Aero Dark**, or **System Default** themes).
* **Views, Side Panel, Tabs & Split View:**
  * **Icon View (`Ctrl+1`)**, **Details View (`Ctrl+2`)**, and **Compact List View (`Ctrl+3`)** with viewport-lazy thumbnail decoding and unified zoom (`Ctrl++`, `Ctrl+-`, `Ctrl+0`, `Ctrl+Scroll`).
  * **Places, Directory Tree & Preview Side Panels** (`Ctrl+E` to switch Places/Tree, `Ctrl+B` to show/hide left pane, `Ctrl+P` to toggle right Preview pane), multi-tab browsing with **Tab Pinning**, **Keyboard Tab Switching** (`Ctrl+Tab` / `Alt+1..9`), middle-click/right-click **Open in New Tab**, optional **Session Restore**, dual-pane split view (`F4`, `F5` Copy, `F6` Move), and overflow breadcrumbs with `Tab` auto-completion (`Ctrl+L`).
* **Search & Pattern Selection:**
  * Centered search bar (`Ctrl+F` / `F3`) with glob/substring matching, `Files`/`Folders`/`Recursive` toggles, and `Modified`/`Created` date filters (`After`, `Before`, `Exact`).
  * Select by Pattern (`Ctrl+S`), Filter by Pattern, and endpoint span selection (`<=>` / `Ctrl+Shift+Space`).
* **File Operations, Custom Actions & XFCE4 Integration:**
  * Asynchronous 128 KB chunked copy/move/delete/trash with conflict resolution, pause/resume/cancel, debug speed throttling, and **10-level Undo & Redo** (`Ctrl+Z` / `Ctrl+Y` / `Ctrl+Shift+Z`).
  * **Create New** submenu (`Folder...`, `Blank File...`, `~/Templates`), atomic two-phase Bulk Rename (`F2`), archive extract/compress (`7z`, `unzip`, `tar`, `unrar`), `~/.config/Thunar/uca.xml` editor, `Send To` targets, native `thunarx-3` `.so` plugins, and one-click XFCE4 default file manager/desktop integration.

---

## Dependencies (Ubuntu / Debian)

    sudo apt update
    sudo apt install -y build-essential pkg-config libgtk-3-dev libglib2.0-dev libthunarx-3-dev

*(Optional runtime tools: `gvfs` for `trash:///` and sidebar/desktop volume mounting, `x11-xserver-utils` (`xrandr`) for Display resolution/DPI switching, `p7zip-full` / `unzip` for archive actions.)*

---

## Build, Install & Run

    # Fast parallel build (produces thunar_cpp_1.08)
    make

    # Size-optimized LTO release build (~410 KB stripped)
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
| `-d`, `--desktop` | Launch in Desktop mode (`~/Desktop` icon & wallpaper manager) |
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
| `Ctrl+Shift+Space` | Toggle selection span (`<=>`) between first and last selected items |
| `Ctrl+M` | Create symbolic link |
| `Ctrl+D` | Add current folder to GTK3 bookmarks |
| `Ctrl+H` | Toggle hidden files |
| `Ctrl+Z` / `Ctrl+Y` (`Ctrl+Shift+Z`) | Undo / Redo Copy, Move, Trash, Single Rename, or Bulk Rename (10-level stack) |
| `Delete` / `Shift+Delete` | Move to Trash / Permanently delete |
