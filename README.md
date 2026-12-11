# Thunar++ (`thunar_cpp`)

A fast, lightweight C++17 / GTK3 / GIO file manager built as a companion and replacement for XFCE4 Thunar. Keeps compatibility with `thunarx-3` `.so` extensions, `~/.config/Thunar/uca.xml`, GTK3 bookmarks, and `xfconf` while adding split view, LRU directory caching, threaded file transfers, and date/time search.

## Features

* **Tabs & Split View:** Reorderable/detachable tabs (`Ctrl+T`, `Ctrl+W`), dual-pane split view (`F4`), and cross-pane Copy (`F5`) / Move (`F6`).
* **Three Views:** Icon, Details (resizable columns + right-click picker for Type, Date Created, Permissions, Owner), and Compact List with selection preserved across switches.
* **Fast Directory Loading:** `statx` metadata, LRU directory cache, safe handling of `/dev`, `/proc`, and `/sys`, shebang detection (`python3`, POSIX shells), and `tumblerd` thumbnail updates.
* **Search:** Name/glob matching, Files/Folders filters, subfolder search, and `All Date` / `Modified` / `Created` with `After` / `Before` / `Exact`, calendar picker, and `HH:MM`.
* **Navigation & Editing:** Type-ahead jump-to-file, overflow breadcrumbs (`Ctrl+L`), folder-name window titles, customizable toolbar order (right-click **Settings**), 30-level Undo (`Ctrl+Z`), and two-phase Bulk Rename.
* **Safe Script Execution:** Double-click/`Enter` opens Python and shell scripts in your default app; executable scripts expose **Execute** as the second right-click item.
* **XFCE & Thunar Ecosystem:** Native `thunarx-3` plugins, `uca.xml` custom actions (including `<range>`), Send To targets, GTK3 bookmarks (`Ctrl+D`), and threaded Copy/Move with Pause/Resume/Cancel and conflict prompts.

## Requirements

* Linux >= 4.11 and glibc >= 2.28 (`statx`)
* `g++` (C++17), `make`, `pkg-config`
* Development headers for `gtk+-3.0`, `gio-2.0`, `gmodule-2.0`, and `thunarx-3`

## Build, Test & Install

```bash
make -j"\$(nproc)"
make -j"\$(nproc)" smoke
sudo make install
```

`Makefile` respects `PREFIX` (default `/usr/local`) and `DESTDIR`. Remove with `sudo make uninstall`.

## Usage

```bash
./thunar_cpp [OPTION...] [--] [PATH|URI...]
```

| Flag | Action |
| :--- | :--- |
| `-h`, `--help` | Show CLI help |
| `-n`, `--new-window` | Open a separate window instead of adding tabs to the running session |
| `-V`, `--version` | Print version (`Thunar++ 1.0.3`) |
| `--` | Stop option parsing (for names starting with `-`) |

Passing a file path opens its parent folder and selects the file.

## Shortcuts

| Keys | Action |
| :--- | :--- |
| `Ctrl+T` / `Ctrl+W` | New tab / close tab |
| `Ctrl+N` | New window |
| `F4` | Toggle split view |
| `F5` / `F6` | Copy / move selection to the other pane |
| `Ctrl+F` / `F3` | Toggle search bar |
| `Ctrl+L` | Edit location bar |
| `Ctrl+H` | Toggle hidden files |
| `Ctrl+D` | Bookmark current folder |
| `Ctrl+M` | Create symlink |
| `Ctrl+S` | Select by wildcard pattern |
| `Ctrl+Z` | Undo copy, move, or trash |
| `F2` | Rename / Bulk Rename |
| `Alt+Left` / `Alt+Right` / `Alt+Up` | Back / Forward / Parent folder |

## Architecture

See [CONTEXT.md](CONTEXT.md) for the module map (`main.cpp`, `context_menu.cpp`, `properties.cpp`, `thunarx_host.cpp`, `app_state.hpp`, and feature headers).
