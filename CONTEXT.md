# Thunar++ (`thunar-cpp`) — Project Context & Architecture

A fast, lightweight C++17 / GTK3 / GIO file manager built as a native replacement/companion for XFCE4 Thunar (tested on Ubuntu 22.04 / XFCE 4.18).

## Build & Run
- **Build:** `make` (compiles `main.cpp` with `g++ -std=c++17 -O2 -Wall` linked against `gtk+-3.0`, `gio-2.0`, `thunarx-3`, `gmodule-2.0`, `dl`, `pthread`)
- **Binary:** `./thunar_cpp`
- **Repository:** `https://github.com`

## Module Map
- **`main.cpp`**: Main GTK3 UI, multi-tab & dual-pane split view (`F4`, `F5` copy to other pane, `F6` move to other pane), dynamic width-fitting breadcrumbs with `...` overflow menu & toggleable/Esc-cancelable `Ctrl+L` location entry, Cairo `GtkGestureDrag` rubber-band selection across Icon/Compact/Details views, `Ctrl+A` fast select-all, `Ctrl+Z` Undo stack (Copy, Cut/Move, Move to Trash), configurable LRU `GtkListStore` directory cache (`0`–`50`), archive extract/compress context actions, `Execute` / `Open with "<Program>"` smart context menu, `Send To` context submenu, drag-and-drop, and `GFileMonitor` live directory & Trash sync.
- **`file_transfer.hpp`**: Threaded `FileTransferManager` with 220ms anti-flash progress dialog, speed & ETA calculation, Pause/Resume/Cancel, conflict resolution (`Overwrite`/`Merge`, `Rename`, `Skip`, `Cancel`, `Apply to all`), safe bottom-up empty directory cleanup on Move, Undo pair reporting, and Debug speed throttle (`1`–`1024 KB/s` with `[Capped from Debug]` badge).
- **`thunarx_host.hpp`**: Native `GTypeModule` + `ThunarxProviderPlugin` + `ThunarxFileInfo` host loading real `/usr/lib/x86_64-linux-gnu/thunarx-3/*.so` extensions (menu providers, property pages, bulk renamers) with live enable/disable filtering.
- **`uca_and_plugins_ui.hpp`**: Parser/serializer/executor for `~/.config/Thunar/uca.xml` (`%F`, `%f`, `%N`, `%n`, `%D`, `%d`), live Thunarx plugin toggles (`~/.config/thunar-cpp/disabled_plugins.txt`), **Send To** settings manager, **XFCE4 Integration** (`.desktop` launcher & default file manager registration + cache limit), and **Debug** speed throttle settings.
- **`sendto.hpp`**: `SendToManager` (`~/.config/thunar-cpp/sendto.conf`) supporting `Desktop (Create Link)`, `Bluetooth Device`, `Mail Recipient`, custom destination folders (Copy), and custom commands, with Reset to Defaults.
- **`bulk_rename.hpp`**: Two-phase collision-safe Bulk Rename dialog (`F2` on multi-selection) supporting search/replace, prefix/suffix, sequence numbering, case conversion, and live `ThunarxRenamer` plugin tabs.
- **`recursive_search.hpp`**: Generation-canceled background `RecursiveSearchEngine` (`F3` / `Ctrl+F`) supporting glob/substring matching, `Files` / `Folders` / `Include Subfolders` filters, symlinked directory traversal with `(dev, ino)` cycle protection, and virtual filesystem skipping (`/proc`, `/sys`, `/dev`, `/run`).
- **`bookmarks_and_openwith.hpp`**: GTK3 `~/.config/gtk-3.0/bookmarks` manager (`Ctrl+D`) and GIO `Open With...` dialog.
- **`metadata.hpp`**: Zero-dependency binary header parsers for PNG, BMP, JPEG, SVG dimensions and WAV/MP3 audio duration.
- **`xfce_integration.hpp`**: `xfconf-query` / `thunar.xml` config persistence (window geometry, view mode, hidden files, unmounted volumes, cache size, debug throttle) and XFCE4 wallpaper setter.

## Next Planned Feature
- Add **"Destination Folder (Move)"** action type in `sendto.hpp` and the **Settings → Send To** dialog alongside `"Destination Folder (Copy)"`.
