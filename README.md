## Thunar++ `v1.0.25`

A fast, lightweight C++17 / GTK3 file manager and complete X11 desktop shell (`thunarcpp -d`) with a Windows 7 / 11 style taskbar, Start Menu, desktop icon grid, drive analyzer, archive VFS, and embedded `mpv` media previewer.

---

### ✨ What's New in `v1.0.25`
* **Live `--reload` Across All Running Instances (`main.cpp`, `desktop_panel.cpp`):** Running `thunarcpp --reload` cleanly terminates all running `thunarcpp` processes, safely withdraws XEmbed system tray applets (`XWithdrawWindow`) without crashing Openbox, and relaunches Desktop Mode (`-d`) plus all open file manager windows with their original arguments.
* **Taskbar Window Actions, `.desktop` Quick Actions & Virtual Start Menu Hiding (`desktop_panel.cpp`, `desktop_panel.hpp`):**
  * Added **New Window** (using `[Desktop Action new-window]` or `--new-window`/`--window`/`-n` flags) and **Send to -> Desktop List / All Desktops** to the taskbar right-click menu.
  * Exposed all `[Desktop Action ...]` entries (e.g., *New Window*, *New Private Window*) in the Start Menu right-click menu, added **Hide from Menu / Unhide in Menu** with a **Show hidden Start Menu items** toggle in **Panel Preferences**, and auto-refreshed stale `.desktop` paths.
* **Borderless Openbox Desktop, Dark Mode Startup Sync & Power/Preview Polish (`main.cpp`, `desktop_grid.hpp`, `desktop_props.hpp`, `media_preview.hpp`):**
  * Removed top separator/border artifacts on the Desktop window across all GTK3/Openbox themes (`tb_sep`, `tpp-desk-scroll`, `<keepBorder>no</keepBorder>`), synced `gsettings color-scheme` on fresh login, and switched live theme reloads to zero-fork `SIGUSR2`.
  * Presentation Mode disables Auto Sleep controls while active; battery percentage LED hides automatically at `100%` (`Full`); Preview Pane collapses cleanly to `0px` and restores inline `mpv` playback when external `mpv` closes.
  * Zero-fork `/sys/class/net` & `/proc/net/wireless` network polling and 3-second `st_dev` `statvfs` caching.

---

### 🛠️ Build, Install & Live Reload
```bash
cmake -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j
./build/thunarcpp --reload
```

#### CLI Options

| Flag | Description |
| :--- | :--- |
| `-d`, `--desktop` | Launch Desktop Mode (wallpaper grid + taskbar panel) |
| `--reload` | Cleanly restart all running `thunarcpp` instances with the new binary |
| `-driveview` | Open directly in `computer:///` Drive View |
| `--wallpaper=<path>` | Set desktop wallpaper on startup |
| `-panel=<mode>` | Override panel style (`win7` or `win11`) |

---

### ⌨️ Keyboard Shortcuts

#### File Manager & Navigation

| Shortcut | Action |
| :--- | :--- |
| `Ctrl+N` | Open new File Manager window |
| `Ctrl+T` | Open new tab |
| `Ctrl+W` | Close active tab |
| `Ctrl+Tab` / `Ctrl+PageDown` | Next tab |
| `Ctrl+Shift+Tab` / `Ctrl+PageUp` | Previous tab |
| `Alt+1` – `Alt+9` | Switch to tab 1–9 (`Alt+9` selects last tab) |
| `Alt+Left` / `Backspace` | Back in history |
| `Alt+Right` | Forward in history |
| `Alt+Up` | Go to parent folder |
| `Ctrl+L` / `F6` | Focus path / location bar |
| `F5` | Refresh current folder |
| `Ctrl+F` | Toggle filter / search bar |
| `Ctrl+H` | Toggle hidden files (`.*`) |
| `Escape` | Clear typeahead / close active search or popup |

#### File Operations & Selection

| Shortcut | Action |
| :--- | :--- |
| `Enter` / `Return` | Open selected file or folder |
| `F2` | Rename selected item (or batch rename when multiple selected) |
| `Ctrl+C` / `Ctrl+X` / `Ctrl+V` | Copy / Cut / Paste files |
| `Ctrl+Shift+C` | Copy selected file paths to clipboard |
| `Ctrl+A` | Select all items |
| `Ctrl+S` | Select items matching pattern |
| `Ctrl+Shift+N` | Create new folder |
| `Ctrl+Shift+Space` | Create new empty file |
| `Ctrl+M` | Add selected folder to sidebar bookmarks |
| `Delete` | Move selected items to Trash |
| `Shift+Delete` | Permanently delete selected items |
| `Alt+Enter` | Open Properties dialog |

#### View, Zoom & Panes

| Shortcut | Action |
| :--- | :--- |
| `Ctrl+1` | Icon View |
| `Ctrl+2` | List / Compact View |
| `Ctrl+3` | Details View |
| `Ctrl++` / `Ctrl+=` / `Ctrl+Wheel Up` | Zoom in |
| `Ctrl+-` / `Ctrl+Wheel Down` | Zoom out |
| `Ctrl+0` | Reset zoom to 100% |
| `Ctrl+P` | Toggle File Preview Pane |
| `Ctrl+B` | Toggle Side Pane (`Bookmarks` / `Tree` / `Hidden`) |
| `F12` | Toggle integrated bottom shell terminal |
| `F3` | Toggle split / dual-pane view |
| `F4` | Open external terminal in current folder |
| `F1` | Open Help / Shortcuts reference |

#### Desktop Mode & Taskbar Panel (`thunarcpp -d`)

| Shortcut | Action |
| :--- | :--- |
| `Super` (Windows key) | Toggle Start Menu |
| `Super+E` | Open File Manager (`Home`) |
| `Ctrl+D` | Toggle Show Desktop (minimize / restore all windows) |
| `Alt+S` | Open Start Menu search |
| `Arrow Keys` / `Shift+Arrows` | Navigate / multi-select icons on Desktop Grid |
| `Ctrl+Wheel` (on Desktop) | Scale Desktop icon size (`36px`–`96px`) |
| `Up` / `Down` / `Enter` | Navigate and launch Start Menu search results |
