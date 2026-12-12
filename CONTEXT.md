# Thunar++ (`thunar-cpp`) — Project Context & Architecture

**Thunar++** is a fast, lightweight C++17 / GTK3 / GIO file manager built as a modern replacement and companion for XFCE4 Thunar. It preserves full compatibility with native `thunarx-3` `.so` extensions, `~/.config/Thunar/uca.xml` custom actions, GTK3 bookmarks, and `xfconf` settings while adding dual-pane split view, LRU directory caching, threaded file operations, and instant type-ahead navigation.

---

## Build & Install

Requires Linux >= 4.11 and glibc >= 2.28 for `statx`. Verified against Ubuntu 26.04 LTS packages (`build-essential`, `pkg-config`, `libgtk-3-dev`, `libglib2.0-dev`, `libthunarx-3-dev`; the `thunar` app package itself is optional, and `gvfs` enables `trash:///` and sidebar mounts outside Xfce). Verified against Ubuntu 26.04 LTS packages (`build-essential`, `pkg-config`, `libgtk-3-dev`, `libglib2.0-dev`, `libthunarx-3-dev`; the `thunar` app package itself is optional, and `gvfs` enables `trash:///` and sidebar mounts outside Xfce).

```bash
make -j"\$(nproc)" && ./thunar_cpp
sudo make install
```

`Makefile` compiles each `*.cpp` to an `.o` object file (tracking `*.hpp` headers), links `thunar_cpp` with `gtk+-3.0`, `gio-2.0`, `gmodule-2.0`, `thunarx-3`, and `-pthread`, and supports `PREFIX` / `DESTDIR` for `install` and `uninstall`.

---

## Module Architecture

*   **`app_state.hpp` (Shared Model & State):**
    *   List-store column enum (`COL_*`), `SortField`, `AppState`, `RubberBandState`, `TabContext`, `MenuActionData`, `CrumbData`, and `TabHeaderData`.

*   **`main.cpp` (Core UI, Views, Navigation & Lifecycle):**
    *   **CLI & Single-Instance Tabs:** Supports `-h`/`--help`, `-V`/`--version`, `-n`/`--new-window`, and `--`. Reuses an open session as tabs by default via `GApplication`; passing a file path opens its parent folder and selects the file.
    *   **Multi-Tab & Dual-Pane Split View:** Detachable/reorderable tabs (`Ctrl+T`, `Ctrl+W`), split-pane mode (`F4`), and cross-pane Copy (`F5`) / Move (`F6`).
    *   **Customizable Toolbar Layout:** Right-click **Settings** to reorder toolbar items (`Move Up`, `Move Down`, `Default`), persisted in `xfconf` (`/misc-toolbar-layout` on channel `thunar`; default `back,fwd,up,new_tab,new_win,split,path,search,arrange,view,settings,sel_span,hidden`).
    *   **Search Bar with Date/Time Filter:** Text/glob filter, `Files`/`Folders`/`Include Subfolders`, plus `All Date`/`Modified`/`Created`, `After`/`Before`/`Exact`, calendar popover, and `HH:MM` spin buttons (lazy-synced to local time when opening `Ctrl+F` / `F3`).
    *   **Three View Modes with Selection Preservation:** Icon View, Details View, and Compact List View with automatic selection restoration when switching views or re-sorting.
    *   **Interactive Details View Columns:** Resizable and clickable column headers (`Name`, `Size`, `Date Modified`, `Date Created`) with GTK sort direction indicators, plus a right-click column header picker to toggle **Type**, **Date Created**, **Permissions**, and **Owner** (persisted via `xfconf`).
    *   **Thunar-Style Type-Ahead Jump-to-File:** Typing printable characters jumps directly to and highlights matching files/folders across Icon, Details, and Compact views (`Backspace` edits prefix, `Esc` or 1.2s timeout resets).
    *   **Single-Syscall Directory Loader & LRU Cache:** Uses `statx(STATX_BASIC_STATS | STATX_BTIME)` per entry, skips magic-byte sniffing on `/dev`, `/proc`, `/sys` and non-regular files (using `O_RDONLY | O_NONBLOCK | O_NOCTTY` elsewhere), inspects `#!` shebangs (`python3` -> `text/x-python3`, POSIX shells -> `application/x-shellscript`), caches `ctype -> mime` and LRU directory stores (`0`–`50` folders), gates `Date Created` formatting on column visibility, uses `tumblerd` (`org.freedesktop.thumbnails.Thumbnailer1`, checked via `NameHasOwner` / `ListActivatableNames`) with in-place updates, and falls back to `GdkPixbuf` for `.jpg`/`.jpeg`/`.png` (plus `.svg` when an `svg` loader is registered) when `tumblerd` is unavailable.
    *   **Script Execution Safety:** Double-click/`Enter` opens Python and shell scripts in the default app; executable scripts expose **Execute** as the second context-menu action (honoring `#!` for shell scripts and running `python3`/`python` for Python).
    *   **Undo Stack & File Operations:** 30-level `Ctrl+Z` Undo stack for Copy, Move, and Trash operations, Cairo rubber-band selection, dynamic overflow breadcrumbs (`Ctrl+L`), folder-name window titles, wildcard select/filter (`Ctrl+S`), path-persisted endpoint span selection toggle (`<=>` / `Ctrl+Shift+Space`, also in multi-item context menus), and Trash management.
    *   **X11 / Wayland Window Geometry Guard:** `is_x11_display()` (`GDK_IS_X11_DISPLAY` under `GDK_WINDOWING_X11`) gates `gtk_window_move()` and `gtk_window_get_position()` so Wayland sessions persist size without overwriting saved X11 coordinates; tiled states skip geometry overwrites.
    *   **X11 / Wayland Window Geometry Guard:** `is_x11_display()` (`GDK_IS_X11_DISPLAY` under `GDK_WINDOWING_X11`) gates `gtk_window_move()` and `gtk_window_get_position()` so Wayland sessions persist size without overwriting saved X11 coordinates; tiled states skip geometry overwrites.
    *   **Deterministic Resource Cleanup:** `TabContext` destroy notifiers, `GFileMonitor` cancellation, `GVolumeMonitor` unrefs, and timer cleanup on window close.

*   **`context_menu.cpp` (Context Menu, Symlinks & Archives):**
    *   Builds item and background menus (`show_context_menu`), creates relative/named symlinks (`Ctrl+M`), dispatches archive extraction (`unzip`, `7z`, `unrar`, `tar`) and compression, and watches archive child exit codes via `g_child_watch_add`.

*   **`properties.cpp` (Single & Multi-Item Properties Dialog):**
    *   General metadata, live `chmod` permissions editor, wrapped left-aligned labels (`xalign(0.0f)` + `PANGO_WRAP_WORD_CHAR`), async folder size calculation for multi-item selections, and `thunarx-3` property-page tabs.

*   **`thunarx_host.hpp` & `thunarx_host.cpp` (Native `thunarx-3` Plugin Host):**
    *   `thunarx_host.cpp` isolates the `G_DEFINE_TYPE_WITH_CODE` boilerplate (`CppThunarxFileInfo`, `CppThunarxModule`) and lazy `GFileInfo` loading so multiple `.cpp` files can include `app_state.hpp` cleanly. Loads native `.so` extensions from the `pkg-config --variable=extensionsdir thunarx-3` directory (`THUNARX_EXTENSIONS_DIR` with multi-arch runtime fallbacks via `detect_thunarx_extensions_dir()` / `ThunarxHost::detect_extensions_dir()`) for context menus, property pages, and bulk renamers, owning an internal `disabled_set` for safe toggle persistence.

*   **`file_transfer.hpp` (Threaded Copy/Move Engine):**
    *   Background worker queue with 128 KB chunked I/O, Pause/Resume/Cancel controls, ETA/speed calculation, 220 ms anti-flash progress dialog, smart conflict resolution (`Overwrite`/`Merge`, `Rename`, `Skip`, `Cancel` + `Apply to all`), and debug speed throttling (`1`–`1024 KB/s`).

*   **`bulk_rename.hpp` (Atomic Two-Phase Bulk Renamer):**
    *   Live preview dialog supporting Search/Replace (Name, Extension, or Both), Prefix/Suffix, zero-padded sequence numbering, Case transforms, and enabled `ThunarxRenamer` plugin tabs, executed via collision-safe two-phase temporary renames. Keep included in a single `.cpp`.

*   **`recursive_search.hpp` (Async Recursive Search):**
    *   Lock-free generation-counter search thread using a single `stat()` per entry with `(dev, ino)` cycle detection, `statx` birth-time filtering, virtual filesystem skipping (`/proc`, `/sys`, `/dev`, `/run`), glob (`fnmatch`) or substring matching, and file/folder filtering.

*   **`uca_and_plugins_ui.hpp` (Custom Actions & Settings Dialog):**
    *   Parses and saves `~/.config/Thunar/uca.xml` (`%F`, `%f`, `%N`, `%n`, `%D`, `%d`, and `<range min max/>`), matches filenames using POSIX `fnmatch(..., FNM_CASEFOLD)`, and provides the tabbed Settings dialog (Thunarx Plugins, Custom Actions, Send To, XFCE4 Default File Manager registration, and Debug Throttle).

*   **`sendto.hpp` (Send To Menu & Persistence):**
    *   Persists custom Send To targets in `~/.config/thunar-cpp/sendto.conf` (`desktop_link`, `bluetooth`, `mail`, `folder` copy, and `%F`/`%f` shell commands).

*   **`bookmarks_and_openwith.hpp` (GTK3 Bookmarks & App Chooser):**
    *   Syncs with `~/.config/gtk-3.0/bookmarks` with trailing-slash path normalization (`Ctrl+D` to bookmark) and integrates `GtkAppChooserDialog` for "Open With...".

*   **`metadata.hpp` (Zero-Dependency Media Header Parser):**
    *   Reads image dimensions (PNG, BMP, SVG, and JPEG with `0xFF` padding handling) and audio durations (RIFF/WAV chunk scan and MP3 MPEG frame scan with large ID3v2 synchsafe tag skipping) directly from binary headers.

*   **`xfce_integration.hpp` (XFCE4 & `xfconf` Integration):**
    *   Loads all `thunar` channel settings in a single `xfconf-query -c thunar -l -v` call (falling back to `~/.config/thunar-cpp/settings.ini` and `thunar.xml`), mirrors writes to `~/.config/thunar-cpp/settings.ini` when `xfconf-query` is unavailable, persists window geometry, view mode, toolbar layout, and Details View column visibility, and sets XFCE desktop wallpapers safely.
