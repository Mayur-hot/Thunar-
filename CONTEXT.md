# Thunar++ (`thunar-cpp` v1.07) — Project Context & Architecture

**Thunar++** is a fast, lightweight C++17 / GTK3 / GIO file manager and desktop icon/wallpaper manager built as a modern replacement and companion for XFCE4 Thunar and `xfdesktop`. It preserves full compatibility with native `thunarx-3` `.so` extensions, `~/.config/Thunar/uca.xml` custom actions, GTK3 bookmarks, and `xfconf` settings while adding dual-pane split view, LRU directory caching, viewport-lazy thumbnail decoding, threaded file operations, and instant type-ahead navigation.

---

## Build & Install

Requires Linux >= 4.11 and glibc >= 2.28 for `statx`. Verified against Ubuntu 26.04 LTS packages (`build-essential`, `pkg-config`, `libgtk-3-dev`, `libglib2.0-dev`, `libthunarx-3-dev`; the `thunar` app package itself is optional, and `gvfs` enables `trash:///` and sidebar/desktop volume mounts outside Xfce).

```bash
make -j"\$(nproc)" && ./thunar_cpp_1.07
```

* **`Makefile` Targets:**
  * `all` (default): Compiles each `*.cpp` with `-std=c++17 -O2 -flto=auto -MMD -MP` (exact per-file header dependency tracking via `*.d`), links `thunar_cpp_1.07` with `gtk+-3.0`, `gio-2.0`, `gmodule-2.0`, `thunarx-3`, and `-pthread`, and strips unneeded symbols.
  * `debug`: Builds an unstripped `-O1 -g -fsanitize=address,undefined` binary (`thunar_cpp_debug`) for runtime memory and UB testing.
  * `install` / `uninstall`: Installs `$(BINDIR)/thunar-cpp` (plus `$(BINDIR)/thunar_cpp_1.07` symlink) and `$(APPDIR)/thunar-cpp.desktop` (`PREFIX ?= /usr/local`).

---

## Module Architecture

*   **`app_state.hpp` (Shared Model & State):**
    *   List-store column enum (`COL_*` including `COL_HAS_THUMB`), `SortField`, `AppState`, `RubberBandState`, `TabContext`, `MenuActionData`, `CrumbData`, and `TabHeaderData`.

*   **`main.cpp` (Core UI, Views, Desktop Layer & Lifecycle):**
    *   **CLI & Single-Instance Tabs:** Supports `-h`/`--help`, `-V`/`--version` (`Thunar++ 1.07`), `-n`/`--new-window`, `-d`/`--desktop`, `-w`/`--wallpaper`, and `--`. Reuses an open session as tabs by default via `GApplication`; passing a file path opens its parent folder and selects the file.
    *   **Desktop Mode (`-d` / `--desktop`):** Renders `~/Desktop` inside a `GDK_WINDOW_TYPE_HINT_DESKTOP` window with cached wallpaper scaling (`center`, `stretch`, `fit`), virtual icons (`Computer`, `Home`, `Trash`, mounted volumes, and `unmounted://<id>` volumes that mount and open on double-click), and live `GVolumeMonitor` auto-refresh.
    *   **Multi-Tab & Dual-Pane Split View:** Detachable/reorderable tabs (`Ctrl+T`, `Ctrl+W`), split-pane mode (`F4`), and cross-pane Copy (`F5`) / Move (`F6`).
    *   **Customizable Toolbar Layout:** Right-click **Settings** to reorder toolbar items (`Move Up`, `Move Down`, `Default`), persisted in `xfconf` (`/misc-toolbar-layout` on channel `thunar`; default `back,fwd,up,new_tab,new_win,split,path,search,arrange,view,settings,sel_span,hidden`).
    *   **Search Bar with Date/Time Filter:** Single-row centered `GtkRevealer` bar with text/glob filter, `Files`/`Folders`/`Recursive`, plus `All Date`/`Modified`/`Created`, `After`/`Before`/`Exact`, and calendar popover (lazy-synced to local date when opening `Ctrl+F` / `F3`).
    *   **Three View Modes & Lazy Viewport Thumbnails:** Icon View (`Ctrl+1`), Details View (`Ctrl+2`), and Compact List View (`Ctrl+3`) with selection restoration, `tumblerd` D-Bus batching (`org.freedesktop.thumbnails.Thumbnailer1`), initial 32-thumbnail budget, and `decode_visible_thumbnails()` on scroll (`value-changed`) and view switches.
    *   **Interactive Details View Columns:** Resizable and clickable column headers (`Name`, `Size`, `Date Modified`, `Date Created`) with GTK sort direction indicators, plus a right-click column header picker to toggle **Type**, **Date Created**, **Permissions**, and **Owner** (persisted via `xfconf`).
    *   **Thunar-Style Type-Ahead Jump-to-File:** Typing printable characters jumps directly to and highlights matching files/folders across Icon, Details, and Compact views (`Backspace` edits prefix, `Esc` or 1.2s timeout resets).
    *   **`dir_fd`-Relative `statx` Loader & LRU Cache:** Opens the target directory once (`O_RDONLY | O_DIRECTORY | O_CLOEXEC`) and issues `statx(dir_fd, name, AT_SYMLINK_NOFOLLOW, STATX_BASIC_STATS | STATX_BTIME)` per entry, inspects `#!` shebangs (`python3` -> `text/x-python3`, POSIX shells -> `application/x-shellscript`), caches `ctype -> mime` and LRU directory stores (`0`–`50` folders), and gates `Date Created`/`Permissions`/`Owner` formatting on column visibility.
    *   **Undo Stack & File Operations:** 30-level `Ctrl+Z` Undo stack for Copy, Move, Trash, Single Rename, and Bulk Rename (using collision-safe two-phase temporary renames), **Create New** helpers (`create_folder_and_rename`, `create_blank_file_and_rename`, `create_from_template_and_rename`), Cairo rubber-band selection, dynamic overflow breadcrumbs (`Ctrl+L`), folder-name window titles, wildcard select/filter (`Ctrl+S`), path-persisted endpoint span selection toggle (`<=>` / `Ctrl+Shift+Space`), and Trash management.

*   **`context_menu.cpp` (Context Menu, Desktop Volume Actions, Symlinks & Archives):**
    *   Builds item, virtual desktop item (`Computer`, `Trash`, `Mount Volume`/`Mount and Open` for `unmounted://`, `Unmount Volume`/`Eject Volume` for mounted drives), and background menus (`show_context_menu`) with a **Create New** submenu (**Folder...**, **Blank File...**, and `~/Templates` entries guarded against `$HOME` fallback), creates symlinks (`Ctrl+M`), and dispatches archive extraction (`unzip`, `7z`, `unrar`, `tar`) and compression.

*   **`desktop_props.hpp` & `win7_theme.hpp` (Desktop Properties & Classic Theme Engine):**
    *   3-tab **Desktop Properties** window: **Backgrounds** (incremental `g_idle_add` directory scan up to 500 wallpapers without blocking UI startup + `Center`/`Stretch`/`Fit`), **Display** (`xrandr` resolution/DPI with 10-second auto-revert confirmation), and **General Settings** (desktop icon toggles + `win7`, `win7_dark`, and `system` GTK3 CSS themes).

*   **`properties.cpp` (Single & Multi-Item Properties Dialog):**
    *   General metadata, live `chmod` permissions editor, `statvfs` disk capacity, cancellable threaded folder size calculation, and `thunarx-3` property-page tabs.

*   **`thunarx_host.hpp` & `thunarx_host.cpp` (Native `thunarx-3` Plugin Host):**
    *   `thunarx_host.cpp` isolates the `G_DEFINE_TYPE_WITH_CODE` boilerplate (`CppThunarxFileInfo`, `CppThunarxModule`) and lazy `GFileInfo` loading. Loads native `.so` extensions from `THUNARX_EXTENSIONS_DIR` (with multi-arch runtime fallbacks via `detect_thunarx_extensions_dir()`) for context menus, property pages, and bulk renamers, tracking loaded `GTypeModule*` instances cleanly.

*   **`file_transfer.hpp` (Threaded Copy/Move Engine):**
    *   Background worker queue with 128 KB chunked I/O, cancellable directory scans, Pause/Resume/Cancel controls, ETA/speed calculation, 220 ms anti-flash progress dialog, smart conflict resolution (`Overwrite`/`Merge`, `Rename`, `Skip`, `Cancel` + `Apply to all`), and debug speed throttling (`1`–`1024 KB/s`).

*   **`bulk_rename.hpp` (Atomic Two-Phase Bulk Renamer):**
    *   Live preview dialog supporting Search/Replace (Name, Extension, or Both), Prefix/Suffix, zero-padded sequence numbering, Case transforms, dotfile-aware stem splitting, and enabled `ThunarxRenamer` plugin tabs, executed via collision-safe two-phase temporary renames.

*   **`recursive_search.hpp` (Async Recursive Search):**
    *   Lock-free generation-counter search thread using a single `stat()` per entry with `(dev, ino)` cycle detection, `statx` birth-time filtering, virtual filesystem skipping (`/proc`, `/sys`, `/dev`, `/run`), glob (`fnmatch`) or substring matching, and file/folder filtering.

*   **`uca_and_plugins_ui.hpp` (Custom Actions, Settings & XFCE4 Integration):**
    *   Parses and saves `~/.config/Thunar/uca.xml` (`%F`, `%f`, `%N`, `%n`, `%D`, `%d`, and `<range min max/>`), supports **Add / Edit Selected / Delete** (plus double-click edit) in the Settings UI, and provides state-synced checkboxes for **Install Application Menu Launcher**, **Use Thunar++ as Default XFCE4 File Manager** (`helpers.rc` + `xdg-mime` + `gio mime` + `~/.local/share/xfce4/helpers/thunar-cpp.desktop`), and **Use Thunar++ as Default XFCE4 Desktop** (replacing `xfdesktop` in autostart and `xfce4-session` failsafe).

*   **`sendto.hpp`, `bookmarks_and_openwith.hpp`, `metadata.hpp` & `xfce_integration.hpp`:**
    *   `sendto.hpp`: Persists Send To targets in `~/.config/thunar-cpp/sendto.conf` (`desktop_link`, `bluetooth`, `mail`, `folder` copy, and `%F`/`%f` shell commands).
    *   `bookmarks_and_openwith.hpp`: Syncs `~/.config/gtk-3.0/bookmarks` (`Ctrl+D`) and integrates `GtkAppChooserDialog`.
    *   `metadata.hpp`: Zero-dependency binary image (PNG, BMP, SVG, JPEG) and audio (RIFF/WAV, MP3) header parser.
    *   `xfce_integration.hpp`: Zero-spawn startup config reader (`settings.ini` + `thunar.xml`) mirroring writes to `xfconf-query` and `xfce4-desktop`.
