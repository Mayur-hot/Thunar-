# Thunar++ (`thunar-cpp`) — Lightweight C++17 / GTK3 File & Desktop Manager

**Thunar++** is a fast, native **C++17 / GTK3 / GIO** desktop file manager, desktop icon & wallpaper manager, bottom taskbar/panel shell, and multi-window-manager X11 session (`thunarcpp-xsession`) built for Ubuntu, Debian, Arch, Fedora, XFCE4, and standalone X11 setups.

---

  - **Timezone Selector, Audio Mixer, Power Mode & Desktop Context Menu**: Added a searchable system Timezone selector (`timedatectl` + `/etc/localtime` fallback) in *Date & Time Settings*, fixed the *Audio Mixer* dialog content layout & live level meters, prioritized `platform_profile` and `energy_performance_preference` over `scaling_governor` on `intel_pstate` CPUs so fresh sessions default to *Balanced*, and moved *Desktop Properties...* to the bottom of the desktop right-click menu.
  - **Panel Monitor Selector & Faster Wi-Fi Menu**: Choose which monitor hosts the taskbar panel in *Panel Preferences*, with faster single-pass `nmcli` Wi-Fi scanning.
  - **Desktop Icon Lock, Auto-Align, Archive Password Prompt & `Ctrl+I` Filter**: Lock desktop icon positions or auto-align them to the grid from the desktop context menu, get an automatic password prompt when extracting encrypted archives, and filter the active folder with `Ctrl+I`.
- **v1.0.56**:
  - **Multi-WM Theme Reload & `xfce4-terminal` Hang Fixes**: Eliminated 25-second `xfce4-terminal` D-Bus activation hangs in `TPP_XSESSION` on Ubuntu 22.04 and other distros, replaced blocking `icewm --restart` and synchronous `xmllint` spawns with detached `setsid` WM signal reloads, and added a 120 ms gallery selection debounce so rapid Openbox/IceWM/Fluxbox theme switching never freezes X11.
  - **Persistent Media Repeat / Loop Controls (`mpv` & `vlc`)**: Added a 3-state Repeat toggle (**Repeat: Off**, **Repeat: One**, **Repeat: All**) synced between the Preview Pane and merged Tray Mini-Player across both `mpv` and `vlc`, saved in `settings.ini`.
  - **Show Desktop, Docked Volume-Popup Mini-Player & Bluetooth TWS Auto-Switch**: Made Show Desktop cleanly minimize and restore windows across Openbox, IceWM, and Fluxbox; docked the Minimized Media Player controls directly inside the Volume popup with `hicolor`/`pixmaps`-resolved `mpv`/`vlc` icons, live seekbar drag time updates, and async pause/seek sync; and added automatic audio output & stream switching when Bluetooth TWS headphones connect.
  - **XDG Desktop Identity (`Unity:Thunar++:XFCE` / `Thunar++:XFCE`), Workspace Switcher & `--reload -f` Fixes**: Exposed `"Unity:Thunar++:XFCE"` (when `libunity` is enabled) and `"Thunar++:XFCE"` (when disabled) across D-Bus and `systemd` activation environments so browser taskbar progress bars and Ubuntu file-chooser portals work seamlessly; fixed `1..4` workspace switcher highlight order, mouse-wheel workspace scrolling, and workspace count preservation across live WM switches; and ensured `--reload -f` restarts the desktop and taskbar panel together.
  - **Zero-Freeze Async UI & Deadlock Hardening**: Moved *About PC* hardware probes, Audio Mixer `pactl`/Bluetooth scans, Live `NetMon` socket scans, `.deb` package metadata queries, GVFS Trash fallback listing, and batched Desktop thumbnail decoding off the GTK main thread; removed `g_usleep` main-loop stalls in compositor, EQ DSP, and network mount polling; and fixed file-conflict dialog close deadlocks, FIFO archive hangs, and `libunity` D-Bus caching.
  - **Ubuntu 22.04 & Multi-Distro `xfce4-terminal` / Multi-WM Fixes**: Prioritized active D-Bus sessions for `xfce4-terminal` launches with subshell `--disable-server` fallback, preserved `XDG_CONFIG_DIRS` and multi-distro Polkit/Openbox paths in `thunarcpp-xsession`, fixed IceWM live switching (`setsid icewm`), and improved custom action `--working-directory` handling.
  - **Smooth Media Seekbar & Video Double-Click Stability**: Prevented song stops/skips when dragging or clicking the Preview Pane seekbar (`450 ms` seek guard + EOF clamping) and eliminated UI hangs when double-clicking video files with the Media Preview Pane open (non-blocking player teardown/IPC, `420 ms` double-click preview debounce, safe XEmbed `mpv` video output, and bounded MP4 metadata probing).
  - **Async Preview Pane & CPack Packaging**: Moved media player IPC polling and Preview Pane audio/video/text metadata loading to background threads with live seekbar drag time updates, and added single-source CMake versioning with `CPack` `.deb`/`.rpm` packaging support.
  - **Recursive Search & Long-Session Stability**: Fixed recursive subfolder search result population and cleaned up GLib timer/pixbuf allocations and `systemd-inhibit` child processes for zero-leak long desktop sessions.
- **v1.0.54**:
  - **Cross-Distro `xfce4-terminal` & Session Portal/Keyring**: Added live D-Bus session verification, automatic `--disable-server` fallback for `xfce4-terminal` in multi-WM sessions, and automatic startup for `gnome-keyring-daemon` and `xdg-desktop-portal`.
  - **PAM Lock Screen & Clean Autostart**: Switched screen unlock to native `libpam` authentication (fixing locale/PTY delays), filtered duplicate screensavers/power managers from XDG autostart to eliminate double login prompts after sleep, and fixed fullscreen game `Alt+Tab` freezes (`picom` unredirect guard + fullscreen snap bypass).
  - **Taskbar Progress Bars, Hot-Reload & Multi-Monitor Wallpapers**: Fixed taskbar progress bars on grouped buttons and when `libunity` D-Bus mode is off, made `--reload` hot-reload themes/configs without closing open tabs, added per-monitor wallpaper scaling, and added hardware Volume OSD feedback.
### ✨ Core Features (Synced with `v1.0.67` Source)

* **Three Fast Views & Viewport-Lazy Thumbnails**:
  * **Icon View (`Ctrl+1`)**, **Details View (`Ctrl+2`)** with toggleable *Type*, *Date Created*, *Permissions*, and *Owner* columns, and **Compact List View (`Ctrl+3`)**.
  * Unified zoom (`Ctrl + Mouse Wheel`, `Ctrl++`, `Ctrl+-`, `Ctrl+0`) from `24px` to `256px` with asynchronous decoding and persistent `~/.cache/thumbnails` caching.
* **Windows 7 Drive & NTFS Partition View (`-driveview` / `computer:///`)**:
  * Displays Linux `/` alongside Windows-style `(C:)`, `(D:)` NTFS partitions with used-space progress bars (red at `≥ 90%`), Mount/Unmount actions, and a Cairo used/free pie chart in the Preview Pane.
* **In-Place Archive Browsing & Writable Archives (`archive://`)**:
  * Browse `.zip`, `.tar`, `.tar.gz`, `.tgz`, `.tar.xz`, `.txz`, `.tar.bz2`, `.tbz2`, `.tar.zst`, `.tzst`, `.deb` (with built-in `apt` Package Installer), `.7z`, `.rar`, `.iso`, and `.squashfs`/`.sb` archives directly inside tabs with breadcrumb navigation, text/image previewing, Copy-to-Extract, and one-click **Extract All** (plus writable `.zip`, `.tar`, `.tar.gz`/`.tgz`).
* **Titlebar-Mixed Tabs, Tab Pinning, Color Groups & Dual-Pane Split View**:
  * Compact titlebar tabs with horizontal wheel scrolling, drag-to-reorder, middle-click close, file drop with hover-switch, right-click **Tab Pinning** & theme-proof **Tab Color Groups** (*Blue*, *Green*, *Orange*, *Purple*, *Red* with Cairo accent bars), `Ctrl+Shift+T` reopen closed tab, and startup session restore.
  * **Dual-Pane Split View (`F4` / `Alt+S`)** with `F5` Copy and `F6` Move between panes.
* **Side Panel (`Places` & Lazy `Directory Tree`) & Preview Pane (`Ctrl+P`)**:
  * Switch between **Places/Bookmarks/Custom App Shortcuts/Devices** and an expandable **Directory Tree (`Ctrl+E`)**, toggle side pane visibility (`Ctrl+B`), or inspect images (with JPEG EXIF), audio/video tags, and text previews in the right-side **Preview Pane (`Ctrl+P`)**.
* **High-Speed Directory Loading, Search & Pattern Selection**:
  * `dir_fd`-relative `statx` + `openat` MIME magic sniffing, configurable LRU folder cache (`0–50` folders), async recursive search (`Ctrl+F` / `F3`) with *Modified* / *Created* date filters, **Select/Filter by Pattern (`Ctrl+S`)**, and `⇄` endpoint span selection (`Ctrl+Shift+Space`).
* **Threaded POSIX File Operations & Atomic Bulk Rename**:
  * `copy_file_range` + 128 KB POSIX sequential Copy/Move engine with conflict resolution (*Overwrite/Merge*, *Rename*, *Skip*, *Cancel*, *Apply to all*), live speed/ETA, job queue, and Pause/Resume/Cancel controls.
  * Two-phase atomic **Bulk Rename** with live preview, rollback safety, and native `ThunarxRenamer` plugin integration.
* **Customizable Context Menus, Isolated Custom Actions (`uca.xml`) & Opt-In `Thunarx-3` Plugins**:
  * Self-contained `~/.config/thunar-cpp/uca.xml` custom actions (never modifies stock Thunar or XFCE settings), configurable **Send To** targets, and opt-in `libthunarx-3` `.so` extensions.
* **Full Desktop Mode (`thunarcpp -d`), Taskbar Panel & Multi-WM X11 Session**:
  * Manages `~/Desktop` icons, wallpapers (*Center*, *Stretch*, *Fit*, *Solid Color*, *None*, *Spotlight*), Windows 7 / Windows 11 style bottom taskbar with customizable Start Menu user picture (`~/.face` / custom image) & Linux icon theme chooser, pinned apps, window list (`Hide window title (icon only)` option), workspace switcher, audio/Bluetooth mixer, brightness/Night Light/power profiles, and live **Openbox / IceWM / Fluxbox** switching via `thunarcpp-xsession`.
  * Built-in **KDE-style Leave Session** confirmation dialog with 30-second countdown, active TTY warning, and **Lock Screen** (`PAM`/`su` password unlock).
* **13 Opt-In Modular Services (Disabled by Default in *Desktop Properties -> Services*)**:
  1. **Window Manager Service**: Live switching between **Openbox**, **IceWM**, and **Fluxbox** using isolated configs under `~/.config/thunar-cpp/wm/` so user WM dotfiles are never modified.
  2. **Spotlight Wallpaper Service**: Rotates desktop wallpapers on login, automatically when Wi-Fi/network connects after login, with automatic validation & cleanup of broken cached images from **Local Backgrounds**, **Bing Daily Wallpaper**, **Custom URL 1...**, **Custom URL 2...**, or **All Enabled + Local Mix** (configurable cache size `10–50`).
  3. **Window Compositor Service**: Live **picom** / **xcompmgr** / custom compositor management with presets (*Smooth Shadows & Fade*, *Transparent Windows & Menus*, *Low-Latency / Gaming*).
  4. **Aero Window Snapping**: Drag windows to screen edges/corners or use `Super+Left/Right/Up/Down` (`window_snap_service.hpp`).
  5. **System Monitor Service**: Taskbar CPU, RAM, auto-detected GPU (Intel `i915`, AMD, NVIDIA), Disk, and Network throughput monitors + live 5-trace Activity Graph, **Live Disk Activity Monitor (`DiskMon`, `fanotify`)**, and **Live Network Activity Monitor (`NetMon`)**.
  6. **Folder Color Tags**: Right-click folders to tint icons (*Blue*, *Green*, *Orange*, *Purple*, *Red*).
  7. **Media Preview Player**: Inline audio/video playback in the Preview Pane via `mpv` or `vlc` with tray minimization, Picture-in-Picture (PiP), and global media keys (`XF86AudioPlay`, `Next`, `Prev`, `Stop`).
  8. **Browser "Show in Folder" (`org.freedesktop.FileManager1`)**: D-Bus service that opens and highlights downloaded files from Firefox, Chrome, Brave, etc.
  9. **Network Browsing (`network:///`)**: GVfs SMB/SFTP/FTP/NFS/WebDAV share discovery and *Connect to Server* dialog.
  10. **`libunity` LauncherEntry Service**: Live download/transfer progress bars drawn directly on taskbar buttons.
  11. **Clipboard History Service**: Taskbar clipboard manager storing recent copied text snippets.
  12. **Equalizer & DSP Service (`libtpp_eq.so`)**: Real-time 10-band 48 kHz PipeWire LADSPA equalizer with JamesDSP preset import, `.vdc` DDC parametric filters, `.irs` FFT stereo/true-stereo convolver, STFT noise reduction, L/R gain/swap/mute, and mono downmix.
  13. **Thunarx-3 Plugins Service**: Opt-in native `libthunarx-3` `.so` plugin loader and settings tab.
* **Plain-Text Translation & RTL Support (`lang.ini`)**:
  * Auto-generates `~/.config/thunar-cpp/lang.ini` on first launch and preserves custom translations across version upgrades.
  * Supports Right-to-Left (RTL) layouts automatically or via `layout=rtl` on line 1 (`# version=1.0.48 keys=... layout=rtl`).

---

### 🛠️ Build & Install

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build -j$(nproc)
sudo cmake --install build
```

#### Dependencies
* **Build**: CMake ≥ 3.16, C++17 compiler (`g++` / `clang++`), `pkg-config`, `libgtk-3-dev`, `libglib2.0-dev`, `libx11-dev`
* **Optional Runtime**: `gvfs` / `gvfs-backends` (Trash, removable drives, SMB/SFTP), `pipewire` + `pulseaudio-utils` (`pactl` for Equalizer & DSP), `mpv` or `vlc` (Media Preview), `picom` or `xcompmgr` (Compositor), `openbox` / `icewm` / `fluxbox` (Multi-WM session), `unzip` / `tar` / `7z` / `unrar` / `bsdtar` (Archive VFS).

---

### 🚀 Command-Line Options

| Flag | Description |
| :--- | :--- |
| **`-d`**, **`--desktop`** | Launch in Desktop Mode (`~/Desktop` icons, wallpaper & taskbar panel) |
| **`-n`**, **`--new-window`** | Open path(s) in a new file manager window instead of a tab in an existing window |
| **`-driveview`** | Open directly in the Windows 7 Drive & NTFS Partition View (`computer:///`) |
| **`-w`**, **`--wallpaper <path>`** | Set the desktop wallpaper image when launching in `-d` desktop mode |
| **`-panel=<mode>`** | Control the bottom taskbar panel in desktop mode (`auto`, `override`, `off`) |
| **`-r`**, **`--reload`** | Hot-reload running `thunarcpp` themes & settings (add **`-f`** to restart WM, Panel & Desktop) |
| **`--safemode`** | Load Desktop Mode with clean default settings (ignores user configs & autostart) |
| **`--debug`** | Show all GTK/GLib theme parsing warnings and `libunity` IPC debug logs |
| **`--notify-relogin`** | Show an update notification prompt offering to reload `thunarcpp` immediately |
| **`-V`**, **`--version`** | Print the installed `Thunar++` version (`1.0.70`) and exit |
| **`-h`**, **`--help`** | Display CLI usage help and exit |

---

### ⌨️ Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| **`F1`** | Open Settings -> Help, Keyboard Shortcuts & About |
| **`Ctrl+1` / `Ctrl+2` / `Ctrl+3`** | Switch to Icon / Details / Compact List View |
| **`Ctrl++` / `Ctrl+-` / `Ctrl+0`** | Zoom In / Zoom Out / Reset Zoom (or `Ctrl` + Mouse Wheel) |
| **`Ctrl+E`** | Switch Side Panel between Places and Directory Tree |
| **`Ctrl+B`** | Show or Hide Side Panel |
| **`Ctrl+P`** | Toggle Right-Side File Preview Pane |
| **`Ctrl+H`** | Toggle Hidden Files |
| **`Ctrl+F` / `F3`** | Toggle Centered Search & Date Filter Bar |
| **`Ctrl+L`** | Toggle Editable Location Bar / Overflow Breadcrumbs (`Tab` completion) |
| **`Ctrl+T` / `Ctrl+W`** | New Tab / Close Current Tab (Right-click tab to Pin or set Color Group) |
| **`Ctrl+Shift+T`** | Reopen Last Closed Tab |
| **`Ctrl+Tab` / `Alt+1..9`** | Cycle Tabs Forward/Backward (`Ctrl+Shift+Tab`) or Jump Directly to Tab 1–9 |
| **`Ctrl+N`** | Open New Window |
| **`F4` / `Alt+S`** | Toggle Dual-Pane Split View / Switch Active Split Pane |
| **`F5` / `F6`** | Copy / Move Selected Items to Opposite Split Pane (or Refresh) |
| **`Ctrl+Shift+N`** | Create New Folder |
| **`F2`** | Rename File (or Bulk Rename when multiple items are selected) |
| **`Ctrl+I`** | Filter Current Folder by Wildcard Pattern (e.g. `*.png`, `*.zip`) |
| **`Ctrl+S`** | Select Items by Wildcard Pattern (e.g. `*.jpg`, `*.zip`) |
| **`Ctrl+Shift+Space`** | Toggle Selection Span (`⇄`) between first and last selected items |
| **`Ctrl+A`** | Select All Items in Active View |
| **`Ctrl+X` / `Ctrl+C` / `Ctrl+V`** | Cut / Copy / Paste Items (`Ctrl+Shift+V` pastes into selected folder) |
| **`Ctrl+Shift+C`** | Copy Selected Full File Path(s) to System Clipboard |
| **`Ctrl+M`** | Create Symbolic Link |
| **`Ctrl+D`** | Add Current Folder to GTK3 Bookmarks |
| **`Alt+Left` / `Alt+Right` / `Alt+Up`** | Back / Forward / Parent Directory (also `BackSpace` & Mouse 8/9) |
| **`Delete` / `Shift+Delete`** | Move to Trash / Permanently Delete |
| **`F12`** | Toggle Embedded Bottom Command Terminal Drawer |
| **`Super+P` / `XF86Display`** | Open Multi-Monitor Display Mode Switcher |
| **`Super+Left/Right/Up/Down`** | Aero Window Tiling / Snapping (when Aero Window Snapping is enabled) |
| **`Arrow Keys` (Desktop Mode)** | Navigate Desktop Grid Icons (`Shift` extends selection, `Enter` opens) |
| **`Type Any Characters`** | Type-Ahead Jump-to-File (`Esc` or 1.2s timeout resets) |

### Recent Enhancements
- **Battery 30%/40% Tiers, Taskbar Click Hardening & `--reload -f`**: Added `< 30%` Critical (red) and `< 40%` Charge Recommended (amber) battery icon/LED states, eliminated taskbar window-click focus hangs, and added `--reload -f` for in-place WM/Panel/Desktop restarts.
- **Click & Navigation Behavior Settings**: Toggle **Single-click to open files and folders** (with 220 ms hover-selection, pointer cursor, and Desktop hover-underline) and **Double-click empty area to go to parent folder** in *Settings → General* with live sync across all open windows, tabs, and the Desktop (fully localized via `lang.ini`).
- **Details View Improvements**: Added sorting by **Permissions** and **Owner**, persistent column widths (`Name`, `Size`, `Date Modified`, `Type`, `Date Created`, `Permissions`, `Owner`) in `settings.ini`, full-row cut-state dimming, multi-row rubber-band drag selection, and accurate `bin_window` header coordinate handling.
- **Cross-Distro Multi-WM Session & Terminal Handling**: Improved `thunarcpp-xsession` D-Bus/runtime initialization, Polkit agent detection, `.desktop` autostart fallback, and D-Bus-aware `xfce4-terminal` invocation across Ubuntu, Debian, Arch, Fedora, and minimal X11 environments.

### Session Startup & Appearance Controls
- **Session Startup Tab**: Manage **Our Own Desktop**, **GNOME Services**, **KDE Services**, and **`~/.config/autostart`** entries with search, category filters, and custom startup app creation.
- **Overlay Scrollbar Toggle & Persistent Services**: Toggle GTK3 auto-hide overlay scrollbars and persist all desktop services (including Aero Window Snapping) across logins.

## What's New
- **v1.0.70**:
  - **Live DiskMon Desktop & Slax `/run/initramfs` Detection**: Captures real-time file/folder creations, deletions, and renames on `~/Desktop` and `/run/initramfs` live persistence directories.
  - **System Monitor Adaptive Byte Units**: Shows `B/s` below `1024` and automatically scales to `KB/s`, `MB/s`, and `GB/s` for both Disk and Network activity.
  - **Zero-Freeze Mini-Player Stop & Start Menu**: Eliminates X11 `_XReply` hangs when stopping the mini-player and immediately pressing the Start Menu.
  - **Codebase Cleanup**: Removed dead code, duplicate shutdown/UI calls, and shadowed globals across core modules.
- **v1.0.69**:
  - **Live DiskMon & NetMon Stability & Adaptive Speed Units**: Fixed a crash when searching or toggling filters in Network Activity Monitor, added adaptive `B/s` -> `KB/s` -> `MB/s` throughput units, and eliminated delayed pipe buffering and non-UTF-8 row drops in Live Disk Activity Monitor.
  - **Smooth Computer View & Mini-Player + Show Desktop Stability**: Moved drive & partition scanning (`computer:///`) off the UI thread, prevented Show Desktop from iconifying `mpv`/`vlc` windows, and fixed mono `.mp3` playback in the Preview Pane when embedded album art is present.
  - **Reliable Start Menu / `Super` Key & Launch Cursor Feedback**: Fixed `Super` / Start button occasionally opening the Calendar after panel rebuilds, and added immediate launch cursor feedback when clicking Start Menu apps, panel shortcuts, Desktop icons, and Computer drives.
  - **Human-Readable & Symbolized UI Hang Traces**: Logs timestamps in your chosen Date & Time format and automatically resolves backtrace offsets to source file/line numbers with `addr2line`.
- **v1.0.68**:
  - **Volume-Popup DSP Switch & Active-Theme EQ Icon**: Placed the Equalizer button directly next to Volume using your active GTK icon theme and added a **`DSP`** ON/OFF checkbox inside the Volume popup.
  - **Mini-Player Speed, Pitch, External Playlist Queue & PiP Aspect/Subtitles**: Added session-remembered Speed (`0.50x`–`2.00x`) and Pitch (`-12` to `+12 st`) controls, one-click **Open Queue in `mpv` / `vlc`** from the Volume/Tray mini-player, and PiP **Aspect Ratio** (`Auto` / `16:9` / `4:3` / `21:9`) + **Subtitle (`CC`)** controls.
  - **12-Hour Spotlight Rotation, Non-Modal Wi-Fi Editor/QR & Calculator Memory**: Rotates Spotlight login wallpapers every 12 hours, makes Wi-Fi Edit and QR Code dialogs non-modal with live `qrencode` detection, saves Calculator mode/base/unit settings, and hardens Ubuntu 22.04 / multi-distro `xfce4-terminal` & multi-WM session startup.
- **v1.0.67**:
  - **NTFS `ntfs-3g` FUSE & Windows Super-Hidden File Support (`Ctrl+H`)**: Detects both `ntfs-3g` FUSE (`0x65735546`) and kernel `ntfs3` (`0x5346544e`) partitions so `Ctrl+H` cleanly hides and shows Windows `FILE_ATTRIBUTE_HIDDEN` (`0x2`) and super-hidden `FILE_ATTRIBUTE_SYSTEM` (`0x4`) files as well as `$RECYCLE.BIN`, `System Volume Information`, `pagefile.sys`, `hiberfil.sys`, and `swapfile.sys`.
- **v1.0.66**:
  - **Progressive SVG Thumbnails & Zero-Freeze UI**: Generates thumbnails for all `.svg`/`.svgz` files in 4-item background waves with persistent `~/.cache/thumbnails` caching across File Manager and Desktop views, makes right-click clipboard checks and drive unmount fallbacks non-blocking, keeps icon/thumbnail caches warm when sorting large folders, and hardens `thunarcpp -r -f` full session reloads on Ubuntu 22.04 and multi-WM sessions.
  - **Opus / Ogg / M4A / MP3 Play Length & Embedded Album Art Preview**: Displays `Length:` in both the Statusbar and Preview Pane for `.opus`, `.ogg`, `.m4a`, `.flac`, `.wav`, and all `.mp3` variants—even when `mpv|vlc` is disabled—along with embedded cover art (`ID3 APIC`, `FLAC`, `M4A covr`, `Ogg/Opus METADATA_BLOCK_PICTURE`) and quick toggles in the toolbar **Panes** menu.
  - **NTFS Hidden Files (`Ctrl+H`) & Start Menu Utility Windows**: Respects Windows `FILE_ATTRIBUTE_HIDDEN` and super-hidden `FILE_ATTRIBUTE_SYSTEM` attributes across both `ntfs-3g` FUSE and kernel `ntfs3` (`$RECYCLE.BIN`, `System Volume Information`, `pagefile.sys`, `hiberfil.sys`, and hidden/system NTFS items) when toggling `Ctrl+H`, and allows Start Menu utility windows to stack naturally with normal windows.
- **v1.0.65**:
  - **Universal Terminal Selector & Isolated Custom Actions**: Choose your preferred terminal (`gnome-terminal`, `xfce4-terminal`, `lxterminal`, `konsole`, `xterm`, etc.) in *Settings -> General*; Thunar++ now uses its own isolated `custom_actions.xml` by default and loads `uca.xml` only when the **Thunarx-3 Plugins Service** is enabled.
  - **HD-Only Orientation-Matched Spotlight & Lazy Wallpaper Index**: Automatically filters out square, mobile/portrait (on landscape screens), and `< 1280px` wallpapers, and caches local wallpaper paths in `spotlight_local_index.txt` when opening *Desktop Properties* so login avoids slow HDD directory scans.
  - **Faster HDD Login & Multi-Distro Session Hardening**: Staggers background XDG autostart entries, paints the desktop & taskbar before starting the compositor or loading desktop icons, and exports `XAUTHORITY`/`XDG_VTNR`/`XDG_SEAT` across Ubuntu 22.04 and other distros.
- **v1.0.62**:
  - **Ubuntu 22.04 & Cross-Distro Multi-WM Session & `xfce4-terminal` Fixes**: Fixed `XDG_CURRENT_DESKTOP` detection order on login, prevented `dbus-update-activation-environment --all` from exporting transient shell variables, stripped `Theme=` in IceWM startup preferences, preferred `xfce4-terminal --disable-server` inside `TPP_XSESSION` with bidirectional fallback, and fixed space-safe `%f` quoting in custom action terminal templates.
  - **Full-Screen Browser Video & Compositor Stability**: Enabled `unredir-if-possible = true` on `picom` (`xrender` backend) so full-screen videos bypass the compositor with 0% idle CPU/GPU, bypassed Aero snap polling on full-screen windows, and aligned dock panel stacking with EWMH full-screen layers so YouTube/browser full-screen playback never freezes.
  - **Busy Cursor Feedback on Slow Disks & Launches**: Displays an immediate `"watch"` busy cursor during directory loads, archive extraction/browsing, drive mounts, and network connections (plus a `"progress"` launch pulse on double-click) so sleeping drives never leave clicks feeling unresponsive.
  - **Resolution-Aware Spotlight & Like / Dislike Voting (`spotlight_prefs.ini`)**: Fetches UHD/1080p/portrait Spotlight & Bing wallpapers matched to your display resolution, adds **♥ Like Wallpaper** (3× rotation weight) and **✕ Dislike & Skip Wallpaper** (permanent skip & cache removal) in *Desktop Properties -> Backgrounds* when Spotlight is enabled.
  - **Start Menu Cleanup**: Added **Remove Invalid Recent** in the Start Menu right-click menu to prune uninstalled applications from your Recent Apps list with one click.
- **v1.0.61**:
  - **Ubuntu 22.04 & Cross-Distro Multi-WM Session & `xfce4-terminal` Fixes**: Dynamically sets `XDG_CURRENT_DESKTOP` (`Unity:Thunar++:XFCE` vs `Thunar++:XFCE`) from `desktop.ini` before D-Bus/portal activation, adds `--close-stderr` to `dbus-launch`, enables fast live-D-Bus `xfce4-terminal` reuse inside `TPP_XSESSION` with bidirectional `--disable-server` fallback, adds fallback execution for `openbox --replace`, and syncs `XDG_CURRENT_DESKTOP` across `systemd --user` and `--reload`.
  - **RTC Auto Power-On / Wake (`rtcwake --local/--utc`) & Immediate Alarm Persistence (`CMakeLists.txt`, `startmenu_service.hpp`)**: Granted passwordless `0666` permissions on `/dev/rtc0`, armed hardware `RTC_AIE` (`alarm_IRQ : yes`) via `rtcwake` with automatic `--local`/`--utc` RTC clock-domain detection, and flushed `alarms.ini` immediately on add/delete.
  - **Custom Action `Enqueue in mpv` Template**: Added an **Enqueue in mpv** preset alongside **Play in mpv**, **Play in VLC**, and **Enqueue in VLC** under *Settings / Custom Actions / Templates...* to append selected audio/video tracks to an active `mpv` IPC queue.
- **v1.0.60**:
  - **Power Plugin Game Mode (`⚡`) & Presentation Mode (`🖥`) Indicators & Calendar Controls**: Shows Pango-styled `⚡` and `🖥` status symbols alongside the taskbar power/battery icon when Game Mode or Presentation Mode is active, keeps Game Mode strictly session-only across reboots, and adds *Today* and *Date & Time Settings...* shortcuts to the clock calendar popup.
  - **Advanced Start Menu Service (`startmenu_service.hpp`)**: Opt-in modular Start Menu suite in *Desktop Properties -> Services* featuring auto-persistent color Sticky Notes (max 10), a Windows 7 style Calculator (Standard, Scientific, Programmer, 15-category Unit Converter (including Pressure, Angle, Frequency, Power, Fuel Economy & Data Transfer Rate), 1-second idle live result preview (`= <result>`), and Birthday/Age Calculator), 12h/24h-synced persistent Alarms with optional scheduled actions (Lock, Sleep, Restart, Shut Down with 10s cancelable warning, and RTC Auto Power-On/Wake), a Countdown Timer & Counter with live taskbar clock badges, a full-screen resolution-adaptive Android/GNOME-style App Launcher, in-menu Web Search (Google, DuckDuckGo, Bing, Brave Search, Wikipedia with live suggestions), an offline World/City Clock with timezone autocomplete, a Quick Translator (English, Hindi, Gujarati, Spanish, French, German, Russian, Arabic, Japanese, Chinese with `⇄ Swap` & `Ctrl+Enter`), and two-step `Esc` search reset.
  - **Logout Teardown & `--reload` / `--reload -f` Memory & WM Hardening**: Flushed all pending INI files, stopped active background services & tray mini-player, and wiped cached archive passwords on logout; cleared icon caches and trimmed heap arenas (`malloc_trim`) on `--reload`; and cleanly restarted the active WM on `--reload -f`.
  - **Lower Desktop Reload Memory Footprint**: Eliminated duplicate eager wallpaper pixbuf decoding in `main.cpp` and added post-reload `malloc_trim(0)` heap cleanup.
  - **Passwordless Power Profile Switching**: Updated `udev` and `tmpfiles.d` sysfs permissions (`scaling_governor`, `energy_performance_preference`, `platform_profile`) so switching between *Power Saver*, *Balanced*, and *Game Mode* works without a password prompt.
  - **RTC Auto Power-On (`wakealarm`) & Idle GPU `0%` Fixes**: Synced RTC wake timestamps with `/sys/class/rtc/rtc0/since_epoch` (UTC/localtime safe) with `tmpfiles.d` + `udev` `0666` permissions active immediately on `cmake --install`, and eliminated 1-jiffy Intel `i915` RC6 sysfs jitter so idle GPU shows `0%` on login.
  - **Seamless Tray Compositor Sync, Terminal Fallback & Encrypted `.7z`/`.rar` Browsing**: Automatically refreshes system tray icon backgrounds when toggling `picom`/`xcompmgr` live, falls back cleanly to `xterm` if the primary terminal fails to launch, and prompts for passwords automatically when opening header-encrypted `.7z` or `.rar` archives.
- **v1.0.59**:
  - **Start Menu Streamlining & Single-Source Versioning**: Removed the experimental macOS / Android App Grid Start Menu mode (`start_layout`) and unified all version strings to `CMakeLists.txt`.
  - **Spotlight Cache Deduplication & Non-Blocking Terminal Launch**: Avoided re-downloading already cached Spotlight/custom wallpapers, synced thumbnail selection on *Next Wallpaper*, and added a 200 ms D-Bus check timeout for `xfce4-terminal` so a stalled session bus never freezes the UI.
  - **Race-Free `--reload -f` & Ubuntu 22.04 Multi-WM Terminal Hardening**: Routed `thunarcpp -r -f` via `SIGUSR1` directly to `thunarcpp-xsession` for seamless in-place WM/panel/desktop restarts without returning to the login screen, imported X11/XDG variables into `systemd --user` & D-Bus activation environments, and guarded `xfce4-terminal --disable-server` across multi-distro sessions.
- **v1.0.58**:
  - **Multi-Distro & Ubuntu 22.04 `xfce4-terminal` / Session Fixes**: Preserved fast D-Bus terminal daemon reuse when a live D-Bus session is active while keeping `--disable-server` isolation inside `thunarcpp-xsession`, added `/etc/xdg/xdg-ubuntu` to `XDG_CONFIG_DIRS`, and validated `XDG_RUNTIME_DIR` ownership.
  - **Tray Mini-Player Autoplay & Freeze-Free Window Close**: Enabled continuous playlist autoplay inside the minimized tray/volume mini-player without changing Preview Pane settings, and fixed a UI hang when closing a File Manager window from the taskbar right-click menu while the mini-player is playing.
  - **Clean Compositor Startup (`picom`)**: Fixed a startup race when switching from Safe Mode back to Normal Mode that previously caused a false *"Another compositor is already running"* OSD warning and left `picom` stopped.
  - **Power Manager Profile Persistence**: Kept *Game Mode (Performance)* strictly session-only in memory while persisting *Balanced* (default) and *Power Saver* across logins.
  - **Unified Date & Time Formats & LED Clock Seconds**: Added **Date Format** and **Time Format** (including `12-Hour + Seconds` and `24-Hour + Seconds`) selectors in *Date & Time Settings*, synchronized across the Panel 7-segment LED Clock, Lock Screen, File Manager Details View, and Properties dialog.
  - **Upgraded Wi-Fi & Network Panel Plugin**: Added *Connect to Hidden Wi-Fi...*, instant cached Wi-Fi list loading with background rescan, Wired Ethernet & VPN/WireGuard profile toggles, Wi-Fi QR Code generator (`qrencode`) in network settings, and an interactive connection status header showing IPv4, Gateway, DNS, frequency band/channel, and link speed (with one-click copy).
- **v1.0.57**:
  - **Multi-WM `xfce4-terminal` & Zero-CPU Session Supervisor (`thunarcpp-xsession.in`, `xfce_integration.hpp`, `uca_and_plugins_ui.hpp`, `wm_switcher_service.hpp`)**: Synced `DBUS_SESSION_BUS_ADDRESS` and `DISPLAY` after session D-Bus startup, removed `||` fallback chaining so non-zero shell exits never spawn duplicate terminal windows, cached WM icon updates, and fixed the `thunarcpp-xsession` supervisor loop so adopted post-reload PIDs sleep cleanly at 0.0% CPU instead of polling `/proc`.
  - **DSP Latency Reporting, Non-Blocking Sink Routing & Single `mpv` Guard (`tpp_eq_ladspa.cpp`, `eq_dsp_service.hpp`, `media_preview_service.hpp`, `main.cpp`)**: Exposed a LADSPA `latency` control port for `.irs` convolver / STFT denoiser A/V sync in browsers and video players, retired old DSP buffers off the real-time audio thread, configured low-latency `512/48000` PipeWire quantum, and cancelled stale `mpv` debounce timers to prevent duplicate miniplayer sessions.
  - **Wallpaper Scaling Preservation, Cached Desktop Thumbnails, Aero Peek Strip & Computer Logout (`main.cpp`, `desktop_props.hpp`, `desktop_grid.hpp`, `desktop_panel.cpp`, `context_menu.cpp`, `i18n.hpp`)**: Preserved `fit`/`center`/`stretch` wallpaper scaling when toggling Spotlight, persisted Freedesktop `~/.cache/thumbnails` for Desktop grid images, hooked pointer enter/leave + root coordinate polling directly on the Show Desktop edge strip, and replaced `Logout (XFCE)...` with `Logout...` (`lang.ini` v1.0.57).
- **Improved Multi-Distro X11 Session & Terminal Support:** Seamless `xfce4-terminal` working-directory launching and fallback on Ubuntu 24.04+ and other distributions, plus cleaner IceWM/Fluxbox/Polkit initialization in `thunarcpp-xsession`.
- **Windows 7 Aero Light Desktop Labels:** Crisp dark text with white shadow/glow for desktop icons under the Aero Light theme.
- **Custom Action Templates:** One-click `Templates...` dropdown in *Settings -> Custom Actions* with auto-detected terminal and media player (Play / Enqueue) presets.
- **Upgraded Archive Creation & Send To Zip:** Choose compression level (`Store` to `Ultra`), password encryption (`AES-256` / `ZipCrypto`), and filename encryption (`-mhe=on`), with overwrite conflict prompts and one-click *Send To -> Compressed (zipped) folder*.
- **Aero Peek & Battery Options:** Hover over the Show Desktop strip to peek at the desktop (toggleable in *Desktop Properties* or strip right-click), slim LED clock digits, and *Hide percentage when full* in the battery menu.
- **Built-in SNTP Sync & Multi-WM Resolution Sync:** Automatic `pool.ntp.org` SNTP fallback with status hint when `systemd-timesyncd` is masked/stopped, plus automatic window and WM workarea clamping on resolution changes.

- **Desktop & Panel Fixes:** Validated/auto-cleaned broken Spotlight cached wallpapers, removed Spotlight right-click menu entries, fixed *Desktop Properties* window stacking, restored GTK3 `_` menu mnemonics, improved Desktop Grid arrow-key selection & auto-scroll, fixed NTP *Sync Now* clock refresh, and preserved `ICEWM_PRIVCFG` on live IceWM theme changes.
- **Windows Spotlight & Wallpaper Context Menu:** Added **Windows Spotlight (Online)** as a wallpaper source, added right-click actions on wallpaper thumbnails (including Spotlight-only *Remove Wallpaper*), and added `Alt`-key mnemonic toggling across context menus and submenus.
- **Panel & Archive Banner Fixes:** Synced Power/Battery popup controls (Night Light, Battery Percentage, Auto-Sleep sensitivity) and cleaned up sleep inhibits when disabled, gated `sysmon` context menu monitor entries on the Services toggle, and restricted the archive banner `Password...` button to `.zip`/`.7z`/`.rar` with `Enter`-key submit.
- **About PC Tab in Desktop Properties:** Added an on-demand **About PC** tab displaying categorized system specs (*Overview & OS*, *CPU & Memory*, *Graphics & Display*, *Storage*, *Battery & Power* with battery health %, Wh capacity, cycle count & power draw, and *Network & Audio*) with one-click **Copy Specs** and **Refresh** actions.
- **Multi-WM Session Cursor & Terminal Hardening:** Applied session cursor themes prior to D-Bus environment export in `thunarcpp-xsession`, tracked fallback autostart PIDs for clean logout cleanup, and handled `/usr/bin/xfce4-terminal` with `--disable-server` fallback in taskbar actions.

- **Cross-Distro Session Stability**: Sets `XDG_SEAT`, `XDG_VTNR`, `XDG_RUNTIME_DIR`, and `dbus-run-session` environment variables with automatic desktop crash recovery so browsers and `xfce4-terminal` run reliably on Ubuntu, Debian, Arch, and Fedora.

- **Reliable Session Tab Restore**: Preserves active tab selection per split pane, pinned tabs, and `archive://` / `network:///` URIs across restarts without single-folder windows overwriting your saved session.

## Recent Updates
- **Date & Time, Audio Mixer & Power Mode (`desktop_panel.cpp`, `context_menu.cpp`)**: Searchable system Timezone selector in *Date & Time Settings*, full *Audio Mixer* tabs & live level meters, `intel_pstate` EPP-aware *Balanced* power profile detection, and *Desktop Properties...* ordered at the bottom of the desktop menu.
