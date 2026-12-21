### ✨ What's New in `v1.0.35`
* **Zero-Dependency `lang.ini` Multi-Language Support (`i18n.hpp`, `main.cpp`, `context_menu.cpp`, `desktop_panel.cpp`, `desktop_props.hpp`, `properties.cpp`):** Auto-creates `~/.config/thunar-cpp/lang.ini` on first launch so users can customize or translate all UI menus, panels, and dialogs without external i18n dependencies, including `layout=ltr|rtl|auto` on Line 1 for full Right-to-Left (RTL) UI mirroring; automatically backs up (`lang.ini.bak.<ver>`), merges new keys, and shows an OSD notification on version upgrades.

### ✨ Previously in `v1.0.34`
* **Media Preview Minimize-to-Tray, Video PiP & Multimedia Keys (`media_preview_service.hpp`, `desktop_panel.cpp`, `desktop_props.hpp`):** Minimize audio playback into a panel tray mini-player (with embedded MP3/FLAC album art & seekbar) or detach videos into a draggable, resizable, fullscreen-capable **Picture-in-Picture (PiP)** window while browsing; added opt-in **Multimedia Keyboard Support** (`Play/Pause`, `Next/Prev`, `Volume/Mute`) with flicker-free Desktop OSD feedback.
* **Cross-Distro Multi-WM Session & Terminal Hardening (`CMakeLists.txt`, `wm_switcher_service.hpp`, `uca_and_plugins_ui.hpp`):** Added `.switching` lock coordination and `desktop.ini` WM persistence in `thunarcpp-xsession` plus cross-distro terminal auto-detection across Ubuntu, Debian, Fedora, openSUSE, and Arch.
* **Configurable Window Grouping (`desktop_panel.hpp/.cpp`):** Added **Window Grouping** (`Never`, `When Panel is Full`, `Always`) in **Panel Preferences** for both Windows 7 and Windows 11 panel styles, complete with a group window switcher popup and **Close All Windows** right-click action.
* **One-Click Power Menu & Battery Percentage Control (`desktop_panel.cpp`):** Added direct one-click **Log Out**, **Sleep**, **Restart**, and **Shut Down** actions in the Battery/Power popup (keeping confirmation on Start Menu **Log Out...**) and moved **Show Battery Percentage** directly into the Battery popup.
* **KDE-Style Logout Dimming & Active TTY Warning (`session_dialogs.hpp`):** Added a translucent dimmed desktop backdrop and active TTY/console session warning to the Leave Session confirmation dialog.

### ✨ Previously in `v1.0.33`
* **Cross-Distro Multi-WM Session & Terminal Support (`CMakeLists.txt`, `xfce_integration.hpp`, `desktop_panel.cpp`):** Initialized `XDG_CURRENT_DESKTOP` and `dbus-update-activation-environment` in `thunarcpp-xsession` for Fedora/openSUSE/Arch login managers, added full `konsole`/`qterminal`/`kitty`/`alacritty`/`wezterm`/`gnome-terminal` support, and matched all terminal windows to taskbar pins.
* **Zero-RAM Archive Streaming, Service Hardening & Faster Parallel Builds (`archive_vfs.*`, `drive_view.*`, `file_transfer.*`, `window_snap_service.hpp`, `clipboard_service.hpp`):** Streamed `.7z`/`.tar.*` extractions directly to disk without RAM buffering, added weak-pointer/state guards across services, and split heavy headers into parallel `.cpp` translation units with precompiled headers.

### ✨ Previously in `v1.0.31`
* **Live Multi-WM Switcher & Login Session (`wm_switcher_service.hpp`, `thunarcpp-session.desktop`):** Switch live between **Openbox**, **IceWM**, and **Fluxbox** without logging out from **Desktop Properties -> Services**, with automatic `.thunarcpp` config backups, `XCURSOR_THEME` sync, synced **Restore Default** config reset for the active WM, panel/keybind conflict suppression, and clean logout teardown.
* **Start Menu Custom App Creator, Shortcut Editor & `.desktop` Quick Actions (`desktop_panel.cpp`, `xfce_integration.hpp`):** Create custom Start Menu apps (`+`), edit `.desktop` shortcuts (`Name`, `Icon`, `Command`, `Run in Terminal`) with one-click **Reset Override**, trigger `[Desktop Action ...]` entries directly from taskbar Window List and Pinned Quick Launch menus, and auto-detect available terminal emulators across distros.
* **Built-In Window Theme Choosers (`desktop_props.hpp`, `wm_theme_gallery.hpp`):** Modeless native **Openbox Window Borders...**, **IceWM Window Theme...**, and **Fluxbox Window Style...** pickers directly in **Appearance** (eliminating any `obconf` dependency) without blocking desktop interaction.
* **Cross-Distro Power Modes & Unified Clock Settings (`desktop_panel.cpp`, `session_dialogs.hpp`):** Added **Power Saver**, **Balanced (Normal)**, and **Game Mode (Performance)** selector in the Power/Battery menu (via D-Bus `PowerProfiles` + kernel sysfs/udev), synchronized 12H/24H clock format across the Panel, Date & Time Settings, and Lock Screen, and added RAM-only scroll persistence + atomic thumbnail caching.
* **Expanded Multi-Distro CI:** Added automated **Ubuntu 26.04** (`.deb`) and **Arch Linux** (`.pkg.tar.zst`) release builds alongside Ubuntu 22.04/24.04, Debian 12, and openSUSE Tumbleweed.

### ✨ Previously in `v1.0.31`
* **Scrollable Desktop Properties `Services` Tab (`desktop_props.hpp`, `unity_service.hpp`, `unity_shim.c`, `window_snap_service.hpp`, `folder_color_service.hpp`, `clipboard_service.hpp`, `media_preview_service.hpp`, `main.cpp`):**
  * **libunity LauncherEntry & Per-Dialog Progress:** Pre-compiled `libunity.so.9` ABI shim (`unity_shim`) + D-Bus progress bar renderer for browsers, plus per-dialog X11 taskbar progress bars on **File Operations** and **Extracting from Archive** windows.
  * **Aero Window Snapping:** Multi-monitor mouse drag-to-edge half/quarter/maximize tiling + optional `Super + Arrow` keyboard snapping, `rc.xml.thunarcpp` backup/restore, and one-click **Restore Default Openbox Config**.
  * **Media Preview Player (`mpv` / `vlc`):** Toggleable inline audio/video preview player with selectable **`mpv`** or **`vlc`** backend and single-instance playback across windows.
  * **Browser "Show in Folder" (`org.freedesktop.FileManager1`):** Optional D-Bus service + activation support so browser downloads open in `Thunar++` and highlight the downloaded file.
  * **Folder Color Tags & Clipboard History:** Right-click folder tinting (`Blue`, `Green`, `Orange`, `Purple`, `Red`) across file manager and desktop grid, plus a RAM-only 20-item Clipboard History panel popup.
* **Windows-Style `Super+R` Run Dialog, Cut Ghosting & Theme/Night Light Polish (`desktop_panel.cpp`, `main.cpp`, `desktop_grid.hpp`, `win7_theme.hpp`):** Added `Super+R` Run dialog (persistent history, autocomplete, terminal/root/folder routing, and Start Menu shortcut), 45% opacity ghosting for cut (`Ctrl+X`) items, `:disabled` styling in Windows 7 Light/Dark themes, persistent **Night Light** slider in the Power menu, and double-click maximize/restore on empty tab titlebar space.

---

### ✨ Previously in `v1.0.25`
* **Live `--reload` Across All Running Instances (`main.cpp`, `desktop_panel.cpp`):** Running `thunarcpp --reload` cleanly terminates all running `thunarcpp` processes, safely withdraws XEmbed system tray applets (`XWithdrawWindow`) without crashing Openbox, and relaunches Desktop Mode (`-d`) plus all open file manager windows with their original arguments.
* **Taskbar Window Actions, `.desktop` Quick Actions & Virtual Start Menu Hiding (`desktop_panel.cpp`, `desktop_panel.hpp`):**
  * Added **New Window** (using `[Desktop Action new-window]` or `--new-window`/`--window`/`-n` flags) and **Send to -> Desktop List / All Desktops** to the taskbar right-click menu.
  * Exposed all `[Desktop Action ...]` entries (e.g., *New Window*, *New Private Window*) in the Start Menu right-click menu, added **Hide from Menu / Unhide in Menu** with a **Show hidden Start Menu items** toggle in **Panel Preferences**, and auto-refreshed stale `.desktop` paths.
* **Desktop Properties `Services` Tab (`unity_service.hpp`, `unity_shim.c`, `window_snap_service.hpp`, `desktop_props.hpp`):**
  * Added **libunity LauncherEntry Service** (disabled by default, persistent in `desktop.ini`) with a pre-compiled `libunity.so.9` (`UnityInspector` + `LauncherEntry`) CMake shared library shim (`unity_shim`) so browsers render live green/amber download progress bars on taskbar buttons without requiring Ubuntu's `libunity9` package, plus native `FileTransferManager` taskbar progress and X11 `UrgencyHint` highlights.
  * Added **Aero Window Snapping** (disabled by default, persistent in `desktop.ini`) for mouse drag-to-edge half-screen, quarter-corner, and top-edge maximize tiling in Openbox with translucent preview overlays, automatic pre-snap size restore, `rc.xml.thunarcpp` backup/restore, and a **Restore Default Openbox Config** button.
* **Titlebar Double-Click Maximize/Restore (`main.cpp`):** Double-clicking empty space in the tab titlebar toggles window maximize/restore.
* **Borderless Openbox Desktop, Dark Mode Startup Sync & Power/Preview Polish (`main.cpp`, `desktop_grid.hpp`, `desktop_props.hpp`, `media_preview_service.hpp`):**
  * Removed top separator/border artifacts on the Desktop window across all GTK3/Openbox themes (`tb_sep`, `tpp-desk-scroll`, `<keepBorder>no</keepBorder>`), synced `gsettings color-scheme` on fresh login, and switched live theme reloads to zero-fork `SIGUSR2`.
  * Presentation Mode disables Auto Sleep controls while active; battery percentage LED hides automatically at `100%` (`Full`); Preview Pane collapses cleanly to `0px` and restores inline `mpv` playback when external `mpv` closes.
  * Zero-fork `/sys/class/net` & `/proc/net/wireless` network polling and 3-second `st_dev` `statvfs` caching.

---

### 📦 Prebuilt Packages (GitHub Releases)
* **Ubuntu 22.04 / 24.04 / 26.04 & Debian 12 (`.deb`):** `sudo apt install ./thunarcpp_*_amd64_*.deb`
* **Fedora (`.rpm`):** `sudo dnf install ./thunarcpp-*-1.x86_64_fedora.rpm`
* **openSUSE (`.rpm`):** `sudo zypper install --allow-unsigned-rpm ./thunarcpp-*-1.x86_64_opensuse.rpm`
* **Arch Linux (`.pkg.tar.zst`):** `sudo pacman -U ./thunarcpp-*-x86_64.pkg.tar.zst`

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
| `--debug` | Print all GTK/GLib theme parsing and runtime warnings |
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
| `Super+R` | Open Windows-style Run command dialog |
| `Ctrl+D` | Toggle Show Desktop (minimize / restore all windows) |
| `Alt+S` | Open Start Menu search |
| `Arrow Keys` / `Shift+Arrows` | Navigate / multi-select icons on Desktop Grid |
| `Ctrl+Wheel` (on Desktop) | Scale Desktop icon size (`36px`–`96px`) |
| `Up` / `Down` / `Enter` | Navigate and launch Start Menu search results |
