# Thunar++ (`thunar-cpp`) — Project Context & Architecture

**Thunar++** is a fast, lightweight C++17 / GTK3 / GIO file manager built as a modern replacement and companion for XFCE4 Thunar. It preserves full compatibility with native `thunarx-3` `.so` extensions, `~/.config/Thunar/uca.xml` custom actions, GTK3 bookmarks, and `xfconf` settings while adding dual-pane split view, LRU directory caching, threaded file operations, and instant type-ahead navigation.

---

## Build & Run

```bash
g++ -std=c++17 -O2 -Wall -Wextra main.cpp -o thunar_cpp \$(pkg-config --cflags --libs gtk+-3.0 gio-2.0 gmodule-2.0 thunarx-3) -ldl -pthread && ./thunar_cpp
```

---

## Module Architecture

*   **`main.cpp` (Core UI, Views, Navigation & State):**
    *   **Multi-Tab & Dual-Pane Split View:** Detachable/reorderable tabs (`Ctrl+T`, `Ctrl+W`), split-pane mode (`F4`), and cross-pane Copy (`F5`) / Move (`F6`).
    *   **Three View Modes with Selection Preservation:** Icon View, Details View, and Compact List View with automatic selection restoration when switching views or re-sorting.
    *   **Interactive Details View Columns:** Resizable and clickable column headers (`Name`, `Size`, `Date Modified`, `Date Created`) with GTK sort direction indicators, plus a right-click column header picker to toggle **Type**, **Date Created**, **Permissions**, and **Owner** (persisted via `xfconf`).
    *   **Thunar-Style Type-Ahead Jump-to-File:** Typing printable characters jumps directly to and highlights matching files/folders across Icon, Details, and Compact views (`Backspace` edits prefix, `Esc` or 1.2s timeout resets).
    *   **Single-Syscall Directory Loader & LRU Cache:** Uses a single `statx(STATX_BASIC_STATS | STATX_BTIME)` call per entry with per-directory UID/GID lookup caching, configurable LRU store caching (`0`–`50` folders), and in-place D-Bus `tumblerd` thumbnail updates that preserve scroll position.
    *   **Undo Stack & File Operations:** 30-level `Ctrl+Z` Undo stack for Copy, Move, and Trash operations, Cairo rubber-band selection, dynamic overflow breadcrumbs (`Ctrl+L`), wildcard select/filter (`Ctrl+S`), and Trash management.
    *   **Deterministic Resource Cleanup:** `TabContext` destroy notifiers, `GFileMonitor` cancellation, `GVolumeMonitor` unrefs, and timer cleanup on window close.

*   **`file_transfer.hpp` (Threaded Copy/Move Engine):**
    *   Background worker queue with 128 KB chunked I/O, Pause/Resume/Cancel controls, ETA/speed calculation, 220 ms anti-flash progress dialog, smart conflict resolution (`Overwrite`/`Merge`, `Rename`, `Skip`, `Cancel` + `Apply to all`), and debug speed throttling (`1`–`1024 KB/s`).

*   **`thunarx_host.hpp` (Native `thunarx-3` Plugin Host):**
    *   Implements `ThunarxFileInfo` and `ThunarxProviderPlugin` on top of `GTypeModule` to load native `.so` extensions (`/usr/lib/x86_64-linux-gnu/thunarx-3`) for context menus, property pages, and bulk renamers, owning an internal `disabled_set` for safe toggle persistence.

*   **`bulk_rename.hpp` (Atomic Two-Phase Bulk Renamer):**
    *   Live preview dialog supporting Search/Replace (Name, Extension, or Both), Prefix/Suffix, zero-padded sequence numbering, Case transforms, and enabled `ThunarxRenamer` plugin tabs, executed via collision-safe two-phase temporary renames.

*   **`recursive_search.hpp` (Async Recursive Search):**
    *   Lock-free generation-counter search thread with `(dev, ino)` cycle detection, virtual filesystem skipping (`/proc`, `/sys`, `/dev`, `/run`), glob (`fnmatch`) or substring matching, and file/folder filtering.

*   **`uca_and_plugins_ui.hpp` (Custom Actions & Settings Dialog):**
    *   Parses and saves `~/.config/Thunar/uca.xml` (`%F`, `%f`, `%N`, `%n`, `%D`, `%d`), matches filenames using fast POSIX `fnmatch(..., FNM_CASEFOLD)`, and provides the tabbed Settings dialog (Thunarx Plugins, Custom Actions, Send To, XFCE4 Default File Manager registration, and Debug Throttle).

*   **`sendto.hpp` (Send To Menu & Persistence):**
    *   Persists custom Send To targets in `~/.config/thunar-cpp/sendto.conf` (`desktop_link`, `bluetooth`, `mail`, `folder` copy, and `%F`/`%f` shell commands).

*   **`bookmarks_and_openwith.hpp` (GTK3 Bookmarks & App Chooser):**
    *   Syncs with `~/.config/gtk-3.0/bookmarks` with trailing-slash path normalization (`Ctrl+D` to bookmark) and integrates `GtkAppChooserDialog` for "Open With...".

*   **`metadata.hpp` (Zero-Dependency Media Header Parser):**
    *   Reads image dimensions (PNG, BMP, SVG, and JPEG with `0xFF` padding handling) and audio durations (RIFF/WAV chunk scan and MP3 MPEG frame scan with large ID3v2 synchsafe tag skipping) directly from binary headers.

*   **`xfce_integration.hpp` (XFCE4 & `xfconf` Integration):**
    *   Loads all `thunar` channel settings in a single `xfconf-query -c thunar -l -v` call (with `thunar.xml` fallback), persists window geometry, view mode, and Details View column visibility, and sets XFCE desktop wallpapers safely.
