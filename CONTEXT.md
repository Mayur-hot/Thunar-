# Thunar++ (`thunar-cpp` v1.08) — Project Context & Architecture

**Thunar++** is a fast, lightweight C++17 / GTK3 / GIO file manager and desktop icon/wallpaper manager built as a modern replacement and companion for XFCE4 Thunar and `xfdesktop`. It preserves full compatibility with native `thunarx-3` `.so` extensions, `~/.config/Thunar/uca.xml` custom actions, GTK3 bookmarks, and `xfconf` settings while adding dual-pane split view, a lazy-loaded directory tree side pane, a unified Panes toolbar menu, LRU directory caching, viewport-lazy thumbnail decoding, threaded file operations, instant type-ahead navigation, and a true Windows 7-style 2D `(col, row)` desktop grid.

---

## Build & Install

Requires Linux >= 4.11 and glibc >= 2.28 for `statx`. Verified against Ubuntu 26.04 LTS packages (`build-essential`, `pkg-config`, `libgtk-3-dev`, `libglib2.0-dev`, `libthunarx-3-dev`; the `thunar` app package itself is optional, and `gvfs` enables `trash:///` and sidebar/desktop volume mounts outside Xfce).

    make && ./thunar_cpp_1.08

* **`Makefile` Targets & Size/Speed Optimizations:**
  * `all` (default): Compiles each `*.cpp` in parallel (`-j$(nproc)`) with `-std=c++17 -O2 -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-unwind-tables` (plus auto-detected `ccache` and `mold`/`lld` linkers), links `thunar_cpp_1.08` with `-Wl,--gc-sections,--as-needed,-O1`, and strips unneeded symbols.
  * `release`: Clean rebuild with `-Os -flto=auto` whole-program size + link-time optimization (~410–430 KB stripped binary).
  * `debug`: Builds an unstripped `-O1 -g -fsanitize=address,undefined` binary (`thunar_cpp_debug`) for runtime memory and UB testing.
  * `install` / `uninstall`: Installs `$(BINDIR)/thunar-cpp` (plus `$(BINDIR)/thunar_cpp_1.08` symlink) and `$(APPDIR)/thunar-cpp.desktop` (`PREFIX ?= /usr/local`).

---

## Module Architecture

* **`app_state.hpp` (Shared Model & State):** List-store column enum (`COL_*` including `COL_ICON_NAME` and `COL_HAS_THUMB`), `SortField`, `AppState` (including unified Panes menu state & right-side Preview Pane widgets), `RubberBandState`, `TabContext`, `MenuActionData`, `CrumbData`, and `TabHeaderData`.
* **`main.cpp` (Core UI, Views, Side Panel, Unified Panes Menu & Lifecycle):**
  * **CLI & Single-Instance Tabs:** Supports `-h`/`--help`, `-V`/`--version` (`Thunar++ 1.08`), `-n`/`--new-window`, `-d`/`--desktop`, `-w`/`--wallpaper`, and `--`. Reuses an open session as tabs by default via `GApplication`; passing a file path opens its parent folder and selects the file.
  * **Unified Panes Toolbar Menu & Side Panel (`Ctrl+E` & `Ctrl+B`):** Single toolbar dropdown (`GtkMenuButton`) switching the left `GtkStack` between **Places** (`ThunarShortcutsView`), a lazy-loaded **Directory Tree** (`ThunarTreeView` with auto-expansion sync and drag-and-drop), or **Hidden** (`Ctrl+B`), plus toggling the right-side **File Preview Pane** (`Ctrl+P`), persisted in `xfconf` (`/last-side-pane`, `/misc-show-preview-pane`) and `settings.ini`.
  * **Collapsible Preview Side Pane (`Ctrl+P`):** Right-side `260px` `GtkRevealer` previewing images (PNG, JPG, BMP, SVG, GIF, WebP scaled `GdkPixbuf` + resolution), UTF-8/ASCII text & extensionless code snippets (first 4 KB with line count & encoding metadata), audio duration, and file metadata; editable location bar (`Ctrl+L`) supports `~` expansion and POSIX `Tab`-key directory completion.
  * **Multi-Tab, Tab Pinning, Keyboard Tab Switching & Dual-Pane Split View:** Detachable/reorderable/pinnable tabs (`Ctrl+T`, `Ctrl+W`, `Ctrl+Tab`/`Ctrl+Shift+Tab`, `Alt+1..9`, middle-click folder to open in new tab, optional startup restore in `session.ini`), clean split-pane toggling (`F4`) that tears down secondary tabs on unsplit, and cross-pane Copy (`F5`) / Move (`F6`).
  * **Customizable Toolbar & Help Dialog (`F1`):** Right-click **Settings** to reorder toolbar items (`Move Up`, `Move Down`, `Default`), symbolic `⇄` (`object-flip-horizontal-symbolic`) endpoint span selection button (`Ctrl+Shift+Space`), plus a **Help (`F1`)** button opening a 3-tab dialog (**Keyboard Shortcuts**, **Features**, and **About & Author**).
  * **Three View Modes & Lazy Viewport Thumbnails:** Icon View (`Ctrl+1`, 4-line filename wrapping up to 56 chars), Details View (`Ctrl+2`), and Compact List View (`Ctrl+3`) with selection restoration, async D-Bus `g_bus_get` `tumblerd` batching, initial 32-thumbnail budget, and `decode_visible_thumbnails()` on scroll.
  * **POSIX `fdopendir` + `dir_fd`-Relative `statx` + `openat` Loader & LRU Cache:** Opens the target directory once (`O_RDONLY | O_DIRECTORY | O_CLOEXEC`), enumerates entries via `fdopendir`/`readdir` without duplicate `lstat()` calls, issues `statx(dir_fd, name, AT_SYMLINK_NOFOLLOW, STATX_BASIC_STATS | STATX_BTIME)` per entry, sniffs `#!` shebangs via `openat(dir_fd, ...)`, caches `ctype -> mime` and LRU directory stores (`0`–`50` folders), and viewport-culls rubber-band selection.
  * **10-Level Undo & Redo Stack (`Ctrl+Z` / `Ctrl+Y` / `Ctrl+Shift+Z`):** Full Undo and Redo across Copy, Move, Trash (with GVFS relative `.trashinfo` path resolution), Single Rename, and Bulk Rename.
* **`desktop_grid.hpp` (Windows 7 2D Desktop Icon & Wallpaper Grid `-d`):**
  * Renders `~/Desktop` inside a `GDK_WINDOW_TYPE_HINT_DESKTOP` (`keep-below`) window with cached wallpaper scaling (`center`, `stretch`, `fit`) and virtual icons (`Computer`, `Home`, `Trash`, mounted volumes, and `unmounted://<id>` volumes).
  * **Windows 7 Column-First 2D Grid & Persistent `(col, row)` Coordinates:** Fills columns top-to-bottom with a bottom horizontal scrollbar on overflow, lets users drag icons onto any empty `(col, row)` cell or swap occupied slots with a live glowing target cell guide, saves coordinates in `~/.config/thunar-cpp/desktop_grid.ini`, highlights folders/Trash when dropping items into them, and prompts for confirmation before moving desktop items to Trash.
* **`context_menu.cpp`, `desktop_props.hpp`, `win7_theme.hpp`, `properties.cpp`, `thunarx_host.hpp/.cpp`, `file_transfer.hpp`, `bulk_rename.hpp`, `recursive_search.hpp`, `uca_and_plugins_ui.hpp`, `sendto.hpp`, `bookmarks_and_openwith.hpp`, `metadata.hpp` & `xfce_integration.hpp`:** Full context menus, 3-tab Desktop Properties (with 10s `xrandr` auto-revert), Aero Light/Dark CSS themes, live `chmod` + threaded `MD5`/`SHA-1`/`SHA-256` Checksums, native `thunarx-3` `.so` plugins, 128 KB chunked threaded Copy/Move with debug throttling, atomic two-phase Bulk Rename, async recursive search, `uca.xml`, `sendto.conf`, and `xfconf` integration.
