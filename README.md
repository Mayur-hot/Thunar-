# Thunar++ (`thunar-cpp`)

Fast, lightweight **C++17 / GTK3 / GIO** file manager built as a modern replacement and companion for XFCE4 Thunar. Keeps compatibility with native `thunarx-3` `.so` extensions, `~/.config/Thunar/uca.xml` custom actions, GTK3 bookmarks, and `xfconf` while working cleanly without the `thunar` app or `xfconfd` installed.

## Features

* **Tabs & split view:** Reorderable/detachable tabs (`Ctrl+T`, `Ctrl+W`), dual-pane split (`F4`), and cross-pane Copy (`F5`) / Move (`F6`).
* **Three views:** Icon, Details (resizable/sortable columns + right-click picker for Type, Date Created, Permissions, Owner), and Compact List with selection preservation.
* **Navigation & selection:** Overflow breadcrumbs (`Ctrl+L`), type-ahead jump, rubber-band drag, wildcard select (`Ctrl+S`) / filter, and path-persisted endpoint span toggle (**`<=>`** / `Ctrl+Shift+Space`, also in multi-item context menus).
* **Search:** Name/glob + `Files`/`Folders`/`Include Subfolders` + Modified/Created date & `HH:MM` filters.
* **File operations:** Threaded Copy/Move queue with Pause/Resume/Cancel, ETA, conflict prompts, 30-level `Ctrl+Z` Undo (Copy/Move/Trash), two-phase Bulk Rename (`F2` on multi-select), and async Properties sizing.
* **Plugins & archive fallbacks:** Auto-detects `thunarx-3` `extensionsdir` via `pkg-config` (with multi-arch fallbacks). When no archive plugin is loaded, exposes **Create Archive...**, **Extract Here**, and **Extract To...** gated on installed CLI tools (`zip`, `unzip`, `tar`, `gzip`/`gunzip`, `bzip2`/`bunzip2`, `xz`, `7z`, `rar`/`unrar`).
* **Config & desktop behavior:** Uses `xfconf` when available and falls back to `~/.config/thunar-cpp/settings.ini`. Guards X11 window positioning on Wayland and avoids overwriting normal geometry while tiled.

## Requirements

* Linux >= 4.11 and glibc >= 2.28 (`statx`)
* Build dependencies (verified on Ubuntu 26.04 LTS):

```bash
sudo apt update
sudo apt install -y build-essential pkg-config libgtk-3-dev libglib2.0-dev libthunarx-3-dev
```

Optional runtime packages: `gvfs` (`trash:///` and sidebar mounts outside Xfce), `tumbler` (thumbnails; without it, `GdkPixbuf` still thumbnails `.jpg`/`.jpeg`/`.png`, plus `.svg` if an SVG loader is installed), `xfconf` (XFCE settings sync), and archive CLI tools above. The `thunar` binary itself is not required.

## Build & Install

```bash
make -j"\$(nproc)"
sudo make install
```

`Makefile` supports `PREFIX` and `DESTDIR` for `install` and `uninstall`.

## Key Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `Ctrl+T` / `Ctrl+W` | New / close tab |
| `F4` | Toggle split view |
| `F5` / `F6` | Copy / move to other pane |
| `Ctrl+Shift+Space` | Toggle `<=>` selection between first and last selected |
| `Ctrl+F` / `F3` | Toggle search bar |
| `Ctrl+L` | Edit location bar |
| `Ctrl+H` | Toggle hidden files |
| `Ctrl+S` | Select by pattern |
| `Ctrl+D` | Bookmark current folder |
| `Ctrl+M` | Create symlink |
| `Ctrl+Z` | Undo Copy / Move / Trash |
| `F2` | Rename / Bulk Rename |
| `Shift+Delete` | Delete permanently |

## Architecture

See [`CONTEXT.md`](CONTEXT.md) for the module map and implementation notes.
