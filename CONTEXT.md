# Thunar++ (`thunar-cpp` v1.09) — Project Context & Architecture

**Thunar++** is a fast, lightweight C++17 / GTK3 / GIO file manager and desktop icon/wallpaper manager built as a modern replacement and companion for XFCE4 Thunar and `xfdesktop`. It preserves full compatibility with native `thunarx-3` `.so` extensions, `~/.config/Thunar/uca.xml` custom actions, GTK3 bookmarks, and `xfconf` settings while adding dual-pane split view, a lazy-loaded directory tree side pane, LRU directory caching, viewport-lazy thumbnail decoding, POSIX sequential I/O transfers, a Windows 7-style interactive desktop icon grid, and instant type-ahead navigation.

---

## Build & Install

Requires Linux >= 4.11 and glibc >= 2.28 for `statx`. Verified against Ubuntu 26.04 LTS packages (`build-essential`, `pkg-config`, `libgtk-3-dev`, `libglib2.0-dev`, `libthunarx-3-dev`; the `thunar` app package itself is optional, and `gvfs` enables `trash:///` and sidebar/desktop volume mounts outside Xfce).

    make && ./thunar_cpp_1.09

* **`Makefile` Targets & Size/Speed Optimizations:**
  * `all` (default): Compiles each `*.cpp` in parallel (`-j$(nproc)`) with `-std=c++17 -O2 -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-unwind-tables` (plus auto-detected `ccache` and `mold`/`lld` linkers), links `thunar_cpp_1.09` with `-Wl,--gc-sections,--as-needed,-O1`, and strips unneeded symbols.
  * `release`: Clean rebuild with `-Os -flto=auto` whole-program size + link-time optimization (~415 KB stripped binary).
  * `debug`: Builds an unstripped `-O1 -g -fsanitize=address,undefined` binary (`thunar_cpp_debug`) for runtime memory and UB testing.
  * `install` / `uninstall`: Installs `$(BINDIR)/thunar-cpp` (plus `$(BINDIR)/thunar_cpp_1.09` symlink) and `$(APPDIR)/thunar-cpp.desktop` (`PREFIX ?= /usr/local`).

---

## Module Architecture

* **`app_state.hpp` (Shared Model & State):** List-store column enum (`COL_*` including `COL_ICON_NAME` and `COL_HAS_THUMB`), `SortField`, `AppState` (including right-side Preview Pane widgets), `RubberBandState`, `TabContext`, `MenuActionData`, `CrumbData`, and `TabHeaderData`.
* **`main.cpp` (Core UI, Views, Side Panel, Desktop Layer & Lifecycle):**
  * **CLI & Single-Instance Tabs:** Supports `-h`/`--help`, `-V`/`--version` (`Thunar++ 1.09`), `-n`/`--new-window`, `-d`/`--desktop`, `-w`/`--wallpaper`, and `--`. Reuses an open session as tabs by default via `GApplication`; passing a file path opens its parent folder and selects the file.
  * **Side Panel (`Ctrl+E` & `Ctrl+B`):** `GtkStack` switching between **Places** (`ThunarShortcutsView`) and a lazy-loaded **Directory Tree** (`ThunarTreeView` with auto-expansion sync and drag-and-drop), plus `Ctrl+B` visibility toggle, persisted in `xfconf` (`/last-side-pane`) first with `settings.ini` fallback.
  * **Desktop Mode (`-d` / `--desktop`):** Hosts `Win7DesktopGrid` inside a `GDK_WINDOW_TYPE_HINT_DESKTOP` (`keep-below`) window with live `GFileMonitor` auto-refresh on `~/Desktop`, `GVolumeMonitor` device updates, and Desktop keyboard shortcuts (`F2`, `Ctrl+A`, `Ctrl+C`/`X`/`V`, `Delete`/`Shift+Delete`).
  * **Multi-Tab, Tab Pinning, Keyboard Tab Switching & Dual-Pane Split View:** Detachable/reorderable/pinnable tabs (`Ctrl+T`, `Ctrl+W`, `Ctrl+Tab`/`Ctrl+Shift+Tab`, `Alt+1..9`, middle-click folder to open in new tab, optional startup restore in `session.ini`), clean split-pane toggling (`F4`) that tears down secondary tabs on unsplit, and cross-pane Copy (`F5`) / Move (`F6`).
  * **Collapsible Preview Side Pane (`Ctrl+P`) & Location Bar `Tab` Completion (`Ctrl+L`):** Right-side `260px` `GtkRevealer` previewing images (scaled `GdkPixbuf` + resolution), UTF-8 text/code snippets (first 4 KB), audio duration, and file metadata; editable location bar supports `~` expansion and POSIX `Tab`-key directory completion.
  * **Customizable Toolbar & Help Dialog (`F1`):** Right-click **Settings** to reorder toolbar items (`Move Up`, `Move Down`, `Default`), plus a **Help (`F1`)** button opening a 3-tab dialog (**Keyboard Shortcuts**, **Features**, and **About & Author**).
  * **Three View Modes & Lazy Viewport Thumbnails:** Icon View (`Ctrl+1`), Details View (`Ctrl+2`), and Compact List View (`Ctrl+3`) with selection restoration, async D-Bus `g_bus_get` `tumblerd` batching, initial 32-thumbnail budget, and `decode_visible_thumbnails()` on scroll.
  * **POSIX `fdopendir` + `dir_fd`-Relative `statx` + `openat` Loader & LRU Cache:** Opens the target directory once (`O_RDONLY | O_DIRECTORY | O_CLOEXEC`), enumerates entries via `fdopendir`/`readdir` without duplicate `lstat()` calls, issues `statx(dir_fd, name, AT_SYMLINK_NOFOLLOW, STATX_BASIC_STATS | STATX_BTIME)` per entry, sniffs `#!` shebangs via `openat(dir_fd, ...)` with zero-allocation `std::string_view` parsing, caches `ctype -> mime` and LRU directory stores (`0`–`50` folders), and viewport-culls rubber-band selection.
  * **10-Level Undo & Redo Stack (`Ctrl+Z` / `Ctrl+Y` / `Ctrl+Shift+Z`):** Full Undo and Redo across Copy (with asynchronous `FileTransferManager` Redo), Move, Trash (with local `Trash/files` + `.trashinfo` snapshot/restore and overlay/mount fallback), Single Rename, and Bulk Rename, plus 120 ms debounced search and natural `g_utf8_collate_key_for_filename` sorting.
* **`desktop_grid.hpp` (Windows 7-Style Interactive Desktop Grid):** `GtkFixed` + Cairo wallpaper canvas (`center`, `stretch`, `fit`) with persistent per-icon `(col, row)` grid coordinates (`desktop_grid.ini`, preserved across Trash/Undo and pruned on permanent delete), live faint grid snap guide and folder/drop highlights during drag-and-drop, rubber-band multi-select across icons, bottom-center Cairo OSD toast notifications (`show_osd`), `left`/`top`/`right` icon alignment, and right-click **Sort By** auto-arrangement.
* **`context_menu.cpp`:** Item (including **Open in New Tab** / **Open in New Window** for folders), virtual desktop item, and background menus (`show_context_menu`), **Create New** submenu (`Folder`, `Blank File`, `~/Templates`), symlinks (`Ctrl+M`), and archive extract/compress.
* **`desktop_props.hpp` & `win7_theme.hpp`:** 3-tab **Desktop Properties** (`Backgrounds`, `Display` with 10-second `xrandr` auto-revert, `General Settings`) and compact token-substituted `win7` / `win7_dark` / `system` GTK3 CSS themes.
* **`properties.cpp`:** Single & multi-item Properties dialog with live `chmod` permissions, `statvfs` disk capacity, on-demand threaded **Checksums** tab (`MD5`, `SHA-1`, `SHA-256` using POSIX `open()` + `posix_fadvise(POSIX_FADV_SEQUENTIAL)`), lifetime-safe `std::shared_ptr` threaded folder size scanners, and `thunarx-3` property pages.
* **`thunarx_host.hpp` & `thunarx_host.cpp`:** Native `thunarx-3` `.so` plugin host with clean `~ThunarxHost()` provider and `GTypeModule` release on shutdown.
* **`file_transfer.hpp`:** Threaded 128 KB chunked Copy/Move engine using POSIX `open()` + `posix_fadvise(POSIX_FADV_SEQUENTIAL)` I/O, weak-pointer `pending_parent_` safety, mutex-synchronized Pause/Resume/Cancel, ETA/speed calculation, smart conflict resolution, and debug throttling (`1`–`1024 KB/s`).
* **`bulk_rename.hpp`:** Live-preview atomic two-phase batch renamer with dotfile-aware stem/extension splitting and `ThunarxRenamer` plugin tabs.
* **`recursive_search.hpp`:** Lock-free generation-counter async search using single-syscall `statx()` with `(dev, ino)` cycle detection and birth-time filtering.
* **`uca_and_plugins_ui.hpp`, `sendto.hpp`, `bookmarks_and_openwith.hpp`, `metadata.hpp` & `xfce_integration.hpp`:** `uca.xml` editor/matcher (with `<charconv>` `std::from_chars`), `sendto.conf` targets, GTK3 bookmarks (`Ctrl+D`), overflow-safe binary image/audio header parsers (`metadata.hpp`), zero-spawn `xfconf` XML config reader with `settings.ini` fallback, async `xfconf-query` persistence, and XFCE4 desktop/file-manager replacement toggles.
