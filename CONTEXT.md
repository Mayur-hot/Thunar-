# Thunar++ (`thunar-cpp` v1.0.16) — Project Context & Architecture

**Thunar++** is a fast, lightweight C++17 / GTK3 / GIO file manager and desktop icon/wallpaper manager built as a modern replacement and companion for XFCE4 Thunar and `xfdesktop`. It preserves full compatibility with native `thunarx-3` `.so` extensions, `~/.config/Thunar/uca.xml` custom actions, and GTK3 bookmarks while adding Opera/Chromium-style titlebar-mixed tabs, dual-pane split view, a lazy-loaded directory tree side pane, a Windows 7 Drive & NTFS Partition view, in-place archive browsing, LRU directory caching, viewport-lazy thumbnail decoding, POSIX sequential I/O transfers, a Windows 7-style interactive desktop icon grid, and instant type-ahead navigation.

---

## Build & Install (CMake)

Requires Linux >= 4.11 and glibc >= 2.28 for `statx`. Verified against Ubuntu 22.04 / 26.04 LTS packages (`cmake`, `build-essential`, `pkg-config`, `zlib1g-dev`, `libgtk-3-dev`, `libglib2.0-dev`, `libthunarx-3-dev`; `gvfs` enables `trash:///` and volume mounts outside Xfce).

    cmake -B build && cmake --build build -j && ./build/thunar_cpp_1.0.16

* **`CMakeLists.txt` Build Types & Optimizations:**
  * `MinSizeRel` (default when `CMAKE_BUILD_TYPE` is unset): Builds with `-Os -flto=auto` whole-program size + link-time optimization and strips unneeded symbols.
  * `Release`: `-DCMAKE_BUILD_TYPE=Release` compiles all `*.cpp` with `-std=c++17 -O2 -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-unwind-tables` (plus auto-detected `ccache` and `mold`/`lld` linkers), links `thunar_cpp_1.0.16` with `-Wl,--gc-sections,--as-needed,-O1`, and strips unneeded symbols.
  * `Debug`: `-DCMAKE_BUILD_TYPE=Debug` builds an unstripped `-O1 -g -fsanitize=address,undefined` binary for runtime memory and UB testing.
  * `install`: `sudo cmake --install build` installs `$(BINDIR)/thunar-cpp`, symlink `$(BINDIR)/thunar_cpp_1.0.16`, and `$(DATADIR)/applications/thunar-cpp.desktop`.

---

## Recent Hardening & Bug Fixes (`v1.0.16`)

* **Windows 11 Centered Panel Style, Quick-Launch Pinning, Date & Time Settings & 32-Bit RGBA System Tray (`desktop_panel.cpp`, `desktop_panel.hpp`, `win7_theme.hpp`):** Added selectable Windows 7 (Classic Left) and Windows 11 (Centered Taskbar & Start) panel styles, standalone Places & Quick-Launch app pinning (via Start Menu or taskbar right-click), Windows-style taskbar window context menus (`Minimize`, `Maximize / Restore`, `Always on Top`, `Close`), full-height 7-segment LCD time with `A`/`P` indicator and optional date toggle, right-click Date & Time Settings dialog (Calendar, `HH:MM:SS` spinners, live 12H preview, NTP sync), auto-hide support, 32-bit RGBA alpha-transparent XEmbed/Java system tray sockets (`_NET_SYSTEM_TRAY_VISUAL` + `snixembed`), 4px Show Desktop edge strip, and X11 `BadWindow` error trapping.
* **Tab Switch, Sidebar Sync & Titlebar Pill Consistency (`main.cpp`):** Fixed GTK3 `switch-page` timing so active tab pills, window titles, and sidebar selections synchronize immediately when switching tabs or closing the final tab (`close_window_on_last_tab`).
* **Archive Extraction Path Sanitization (`archive_vfs.hpp`):** Added `sanitize_archive_relpath` to strip `..` traversal segments during archive extraction and removed dead unreachable code.
* **Drive View Root Filesystem Detection (`drive_view.hpp`):** Resolved `Linux /` filesystem type directly from `/proc/mounts` (skipping `rootfs`) instead of looking up `"/"` in the device map.
* **Properties Dialog Timer Safety & Search Cache Hardening (`properties.cpp`, `main.cpp`, `file_transfer.hpp`):** Guarded background directory/checksum poll callbacks against closed dialogs, fixed symlink detection in `make_unique_renamed_path`, and prevented generic `application/octet-stream` icon cache collisions in recursive search.

---

## Module Architecture

* **`app_state.hpp` (Shared Model & State):** List-store column enum (`COL_*` including `COL_ICON_NAME` and `COL_HAS_THUMB`), `SortField`, `AppState` (including `header_bar`, `title_tab_box`, and right-side Preview Pane widgets), `RubberBandState`, `TabContext`, `MenuActionData`, `CrumbData`, and `TabHeaderData`.
* **`main.cpp` (Core UI, Titlebar Tabs, Views, Side Panel, Desktop Layer & Lifecycle):**
  * **Opera/Chromium Titlebar-Mixed Tabs (`GtkHeaderBar`):** Custom CSD titlebar (`rebuild_titlebar_tabs`) hosting horizontally scrollable tab pills with a dynamic Chrome-style `+` new tab button positioned directly after the last tab, window controls, middle-click close, drag-to-reorder, file drag-and-drop with 450ms hover-to-switch, right-click pin/close menu, and active-pane tab syncing in Split View (`F4` / `Alt+S`).
  * **CLI, Single-Instance Tabs & Session Restore:** Supports `-h`/`--help`, `-V`/`--version`, `-n`/`--new-window`, `-d`/`--desktop`, `-driveview`/`--driveview`, `-w`/`--wallpaper`, and `--`; persists open and pinned tabs across both primary and secondary split panes in `session.ini`.
  * **Side Panel (`Ctrl+E` & `Ctrl+B`) & Preview Pane (`Ctrl+P`):** `GtkStack` switching between **Places** and lazy-loaded **Directory Tree**, plus right-side `260px` `GtkRevealer` file previewer and `Tab`-completing location bar (`Ctrl+L`).
  * **Three View Modes & POSIX `fdopendir` + `statx` + `openat` Loader:** Icon (`Ctrl+1`), Details (`Ctrl+2`), and Compact (`Ctrl+3`) views with per-folder View/Sort persistence (`folder_prefs.ini`), LRU directory cache (`0`–`50` folders), D-Bus `tumblerd` thumbnail batching, and viewport-culled rubber-band selection.
* **`drive_view.hpp` (`computer:///` & `-driveview`):** Windows 7-style drive & NTFS partition view displaying `Linux /` alongside `(C:)`, `(D:)`, etc., zero-fork `/run/udev/data` filesystem detection, used-space progress bars (red at ≥ 90%), right-click Mount/Unmount/Properties, and a Cairo used/free pie chart in the Preview Pane.
* **`archive_vfs.hpp` & `deb_installer.hpp` (`archive://` & `.deb` Installer):** Async-loaded read-only virtual filesystem with a 4-archive LRU cache for browsing `.zip` (native central directory + `zlib` inflate, `O(1)` offset lookup), `.tar`/`.tar.gz`/`.tgz` (`gzopen`), `.tar.xz`/`.txz`/`.tar.bz2`/`.tbz2`/`.tar.zst`/`.tzst` (`tar`), `.deb` (`dpkg-deb`/`ar` exposing `DEBIAN/` + payload tree), and `.rar`/`.7z`/`.iso`/`.squashfs`/`.sb` archives, paired with a built-in GTK3 `.deb` Package Installer dialog (`pkexec apt-get install` with live progress bar and auto-scrolling log).
* **`desktop_grid.hpp`, `desktop_panel.hpp/.cpp` & `desktop_props.hpp`:** Built-in customizable XFCE4-style desktop panel (Start/Places menu, X11 taskbar, System Tray, Volume, Battery, 7-segment LCD clock, 5px Show Desktop strip) plus  Windows 7-style interactive desktop icon grid (`desktop_grid.ini`, drag snap guides, rubber-band multi-select, arrow-key navigation, OSD toast) and 3-tab Desktop Properties (*Backgrounds* with threaded viewport-lazy thumbnails, *Display* `xrandr` + 10s auto-revert, *General Settings* + Aero themes).
* **`context_menu.cpp` & `win7_theme.hpp`:** Context menus (including `can_trash_path` smart permanent delete for external/NTFS partitions), `Create New` templates, symlinks (`Ctrl+M`), archive extract/compress, and token-substituted `win7` / `win7_dark` / `system` GTK3 CSS themes (including `headerbar` and `.chrome-tab` styling).
* **`properties.cpp`, `thunarx_host.*`, `file_transfer.hpp`, `bulk_rename.hpp`, `recursive_search.hpp`, `uca_and_plugins_ui.hpp`, `sendto.hpp`, `bookmarks_and_openwith.hpp`, `metadata.hpp`, `xfce_integration.hpp`:** Fast POSIX `fdopendir`/`fstatat` hardlink-deduplicated folder size scanner, dynamic multi-selection icons (folder, file, and composite folder+file mixup), live `chmod` permissions, threaded checksums (`POSIX_FADV_SEQUENTIAL`), native `thunarx-3` `.so` plugin host, 128 KB threaded Copy/Move engine (with debug speed throttling), atomic two-phase Bulk Rename, cycle-safe async recursive search, `uca.xml`/`sendto.conf` editors, GTK3 bookmarks, and XFCE4 integration toggles.