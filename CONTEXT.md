# Thunar C++ (GTK3 + C++17) Project Summary
- **Files**: `main.cpp`, `Makefile`, `xfce_integration.hpp`, `thunarx_host.hpp`, `uca_and_plugins_ui.hpp`, `bulk_rename.hpp`, `file_transfer.hpp`, `bookmarks_and_openwith.hpp`, `recursive_search.hpp`, `metadata.hpp`
- **Features Built**:
  - Multi-tab & Dual-Pane Split View (`F4`, `F5` Copy to Other Pane, `F6` Move to Other Pane)
  - Threaded File Transfer Manager with Pause/Resume/Cancel, ETA, 220ms anti-flash delay, and Overwrite/Merge/Rename/Skip/Apply-to-All conflict dialog
  - Thunarx-3 `.so` plugin host (`thunar-archive-plugin`, etc.) & `uca.xml` Custom Actions editor
  - Two-phase Bulk Rename dialog, `F3` search bar with wildcard (`*.jpg`) + background recursive subfolder search
  - Custom GTK3 bookmarks (`Ctrl+D`), unmounted volume mounting (`GtkMountOperation` + `gio`), FreeDesktop Trash fallback, ELF vs Bash magic-byte icon detection & direct execution, and synced View radio menus
