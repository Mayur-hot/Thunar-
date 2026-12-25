# Thunar++ (`thunar-cpp` v1.0.47)

## New in v1.0.47
- **Taskbar Hide Window Title & Plugin-Aware Grouping (`Panel Preferences`)**: Added **Hide window title (icon only)** support for both Windows 7 and Windows 11 panel styles, plus dynamic `"When Panel is Full"` grouping that accounts for all active panel plugins and system tray icons.
- **Spotlight Wallpaper Service & Solid Color / None Backgrounds (`Desktop Properties`)**: Added **Solid Color** (with color picker) and **None** background modes, plus **Spotlight Wallpaper Service** (`Local Backgrounds`, `Bing Daily Wallpaper`, `Bing + Local Mix`) with automatic login rotation, duplicate-free Bing hash caching (`10`–`365`), a **Spotlight Cache** category filter in **Backgrounds**, `◀ Previous` / `Next ▶` buttons, desktop right-click **Next / Previous Spotlight Wallpaper** menu items, and high-contrast desktop icon drop shadows + text-fitted label pills for bright wallpapers.
- **Fluxbox & Multi-WM Polish**: Fixed OSD, Screenshot Toast, and Activity Graph positioning on Fluxbox via override-redirect, fixed desktop window resolution restoration after exiting low-resolution games on Fluxbox, moved **Window Manager Service** to the top of **Desktop & UI Services**, and honored the user's **Default Terminal** preference across all terminal execution commands.
- **Live Multi-WM Session & Cross-Distro `xfce4-terminal`**: Fixed session logout to LightDM/GDM on Ubuntu and other distros when switching live between Openbox, IceWM, and Fluxbox (`--replace` + detached `setsid`), and improved `xfce4-terminal --disable-server` detection via `--help-all`.
- **Stability, Race-Condition & Codebase Hardening**: Fixed screenshot toast recursion crash, safe X11 system tray filter teardown, `FileTransferManager` timer lifetime guards, atomic PipeWire EQ shared-memory updates, non-blocking `libunity` progress signals, and view/DnD deduplication.

## Previously in v1.0.45
- **Default Terminal & File Manager Selectors (`Desktop Properties -> General Settings`)**: Choose your preferred terminal (`xfce4-terminal`, `gnome-terminal`, `konsole`, `kitty`, `alacritty`, etc.) and default file manager (`Thunar++`, `Thunar`, `Nautilus`, `Dolphin`, `Nemo`, `PCManFM`) with automatic `xdg-mime` / XFCE `helpers.rc` sync and a built-in **Open Terminal Here** context menu action.
- **PipeWire Equalizer & DSP Stability & Unity Gain**: Fixed Audacious seek freezes (`node.always-process = true`), 100% unity sink/stream gain lock at `0 dB`, lock-free background `.vdc`/`.irs` loading, Bluetooth/USB hotplug sink re-routing, and multi-distro `libtpp_eq.so` detection with dependency status warnings.
- **Streamlined Audio Mixer & Startup Power Sync**: Removed duplicate Equalizer controls from the Audio Mixer in favor of the opt-in DSP service, synced Power Mode on startup/reload regardless of panel icon visibility, and hardened multi-distro `thunarcpp-xsession` + openSUSE RPM CI builds.

## Previously in v1.0.44
- **Opt-In Equalizer & DSP Service (`eq_dsp_service.hpp` + `libtpp_eq.so`)**: Zero-overhead opt-in PipeWire LADSPA DSP service with a dedicated panel icon, 10-band Winamp EQ & presets, ViPER DDC (`.vdc`), 4-channel True-Stereo Partitioned FFT Convolver (`.irs`), native C++ STFT Denoiser, Mono Downmix (`L+R`), and one-click **Reset to JamesDSP** import.
- **System Monitor Panel Plugin (`CPU`, `RAM`, `DSK`, `NET`)**: Live panel readout, dynamic tooltip synced with enabled metrics, color-coded 4-trace Activity Graph with legend, and right-click launcher for all installed system monitors (`lxtask`, `xfce4-taskmanager`, `mate-system-monitor`, `gnome-system-monitor`, `plasma-systemmonitor`, `btop`, `htop`, `top`, or custom command).
- **Live Disk Activity Monitor (`disk_monitor.hpp`)**: Real-time `fanotify` file I/O monitor (`CREATE`, `WRITE`, `DELETE`, `RENAME`, `READ`, `OPEN`) supporting mixed `overlayfs` + `squashfs` + `ext3` + `NTFS` filesystems, color-coded operations, 50 ms UI batching, configurable line cap (up to 10,000), folder/path exclusions, double-click reveal in Thunar++, and CSV export.
- **Live Network Activity Monitor (`net_monitor.hpp`)**: Real-time `/proc/net/{tcp,tcp6,udp,udp6}` + `/proc/<pid>/fd` per-process socket monitor with color-coded states, asynchronous reverse-DNS hostname resolution, per-interface RX/TX speeds, CSV export, and process controls.
- **Passwordless Bluetooth Radio Toggle & Audio Mixer Sync (`desktop_panel.cpp`)**: Added a passwordless **Enable Bluetooth** toggle at the bottom of the Audio Mixer Playback tab (`rfkill` + `bluetoothctl power` + `blueman-applet` systray lifecycle) with automatic paired-device and codec row visibility sync across the Audio Mixer and panel volume popup.
- **Multi-WM X11 Session (`thunarcpp-xsession`) & Cross-Distro `xfce4-terminal`**: Installs `/usr/bin/thunarcpp-xsession` and `/usr/share/xsessions/thunarcpp.desktop` across Ubuntu/Debian, Fedora, Arch, openSUSE, Void, and Alpine with dynamic Polkit autostart discovery, `gnome-keyring-daemon` initialization, `XDG_CONFIG_DIRS` menu prefixing, HiDPI `Xft.dpi` preservation across live WM switches, portable POSIX process matching, and `-e '/bin/sh -c ...'` `xfce4-terminal` launch handling.


**Thunar++** is a fast, lightweight C++17 / GTK3 / GIO file manager and Windows 7/11-style desktop environment for X11/XFCE4. It preserves full runtime compatibility with `thunarx-3` `.so` extensions, `~/.config/Thunar/uca.xml` custom actions, and GTK3 bookmarks while adding titlebar-mixed tabs, dual-pane split view, virtual archive browsing, Windows 7 Drive & NTFS Partition view, and a live-switchable multi-WM desktop shell.

---

### ✨ Core Features (Synced with `v1.0.44` Source)

#### File Manager & Browsing
* **Three View Modes & Viewport-Lazy Thumbnails:** Icon View, Details View (toggleable `Type`, `Date Created`, `Permissions`, and `Owner` columns), and Compact List View with unified zoom (`24px`–`256px`), per-folder view/sort memory (`folder_prefs.ini`), LRU folder caching (`0`–`50` folders), and async thumbnail caching (`~/.cache/thumbnails`).
* **Opera/Chromium Titlebar Tabs & Split View:** Titlebar-mixed tabs with drag-to-reorder, color groups (`Blue`, `Green`, `Orange`, `Purple`, `Red`), tab pinning with startup session restore (`session.ini`), drag-drop hover switching, and Dual-Pane Split View (`F4`) with `F5` Copy / `F6` Move between panes.
* **Side & Preview Panes + Integrated Terminal:** Switchable `Places` / `Directory Tree` (`Ctrl+E`) / `Hidden` (`Ctrl+B`) side pane, resizable right-hand File Preview Pane (`Ctrl+P` with image/EXIF including extensionless files like `~/.face`, text, audio/video metadata, and inline `mpv`/`vlc` player), and an integrated bottom shell terminal (`F12`).
* **Windows 7 Drive & NTFS Partition View (`computer:///` / `-driveview`):** Displays `Linux /` alongside Windows-style `(C:)`, `(D:)` partitions with used-space progress bars (red at `>= 90%`), per-partition **Automount / Disable Automount** (lazy background GIO mount) and **Hide Drive** toggles (`drive_prefs.ini`), a **Show hidden drives** filter, mount/unmount actions, and a Cairo used/free pie chart in the Preview Pane.
* **In-Place Archive VFS (`archive://`) & Built-in `.deb` Installer:** Browse `.zip`, `.tar`, `.tar.gz`/`.tgz`, `.tar.xz`, `.tar.bz2`, `.tar.zst`, `.7z`, `.rar`, `.iso`, `.squashfs`/`.sb`, and `.deb` packages directly inside tabs; add/delete/create folders inside `.zip`/`.tar`/`.tar.gz`; and install or reinstall `.deb` packages via the built-in `apt-get` GUI installer (with installed-version status detection).
* **POSIX Transfer Engine, Search & Bulk Rename:** 128 KB sequential I/O (`copy_file_range` / `POSIX_FADV_SEQUENTIAL`) with Pause/Resume/Cancel, queue management, conflict resolution, async recursive search with Modified/Created date filters, wildcard Select/Filter by Pattern, `Ctrl+Shift+Space` endpoint span selection, and two-phase atomic Bulk Rename.
* **Multi-Language & RTL Mirroring (`lang.ini`):** Zero-dependency `~/.config/thunar-cpp/lang.ini` with `layout=ltr|rtl|auto` Arabic/Hebrew/Persian/Urdu RTL UI mirroring and automatic version-upgrade key merging.

#### Desktop Mode & Taskbar Panel (`thunarcpp -d`)
* **Windows 7 & Windows 11 Taskbar Styles:** Configurable panel position (`Bottom`, `Top`, `Left`, `Right`), row size (`24px`–`64px`), auto-hide, resolution-adaptive 3-mode Window Grouping (`Never`, `When Panel is Full`, `Always`), live window title updates, mouse-wheel window cycling (including per-group cycling), theme-matched 32-bit ARGB System Tray, Speaker & Microphone volume popup with built-in PulseAudio/PipeWire **Audio Mixer** (live Cairo peak level bars, crossed mute icons & BIOS/hardware mic detection), Workspace Switcher (`1`–`8`), LCD 7-segment Clock & Calendar, CPU, RAM & Disk Activity monitor (`sysmon` with right-click metric toggles and floating multi-line Activity Graph), `nmcli` Wi-Fi/Static IP/DNS manager, and Screenshot tool with Region/Area rubberband selection, `3s`/`5s`/`10s` countdown timer & toast preview.
* **Power, Brightness, Night Light & Lock Screen:** Backlight brightness (`logind` / sysfs / `brightnessctl` / `xrandr`, plus mouse-wheel `±5%` adjustment on the panel battery/power icon), Night Light gamma warmth slider, Touchpad toggle, CPU Power Modes (`Power Saver`, `Balanced`, `Game Mode`), Presentation Mode with D-Bus sleep-inhibit tracking, 7-segment LED battery percentage, one-click power actions, KDE-style Leave Session dialog (with active TTY warning), and native Lock Screen (`Ctrl+Alt+L`).
* **10 Opt-In Modular Services (`Desktop Properties -> Services`):**
  1. **libunity LauncherEntry (`libunity.so.9` shim + D-Bus):** Live green/amber download progress bars on browser taskbar buttons and File/Archive progress dialogs.
  2. **Aero Window Snapping:** Multi-monitor drag-to-edge half/quarter/maximize tiling + optional `Super+Arrow` snapping.
  3. **Folder Color Tags:** Right-click folder tinting (`Blue`, `Green`, `Orange`, `Purple`, `Red`) across file manager and desktop grid.
  4. **Clipboard History:** RAM-only 20-item clipboard snippet history popup in the panel.
  5. **Media Preview Player (`mpv` / `vlc`):** Inline preview player with Minimize-to-Tray mini-player (embedded MP3/FLAC cover art), draggable/resizable/fullscreen Video Picture-in-Picture (PiP), and optional multimedia keyboard keys (`XF86Audio*`).
  6. **Browser "Show in Folder" (`org.freedesktop.FileManager1`):** Opens browser downloads in `Thunar++` and highlights the target file.
  7. **Start Menu (`Recent`, `Favorites` & `Expand All`), Live Multi-WM Switcher & Theme Galleries:** Includes a collapsible `Recent` / Frequently Used apps section, `Expand All / Collapse All` category toggle, and live switching between Openbox, IceWM (`icewm-session`), and Fluxbox (`startfluxbox`) with XDG autostart support across Ubuntu, Debian, Fedora, openSUSE, and Arch without logging out, plus modeless Cairo window border/theme galleries.
  8. **Window Compositor Service (`picom` / `xcompmgr` / Custom):** Configurable drop shadows, smooth fading, RGBA transparency presets, KDE-style 60fps desktop/panel startup fade-in, and dimmed logout backdrop across Openbox, IceWM, and Fluxbox.
  9. **Network Browsing & Connect to Server (`network:///`):** Opt-in GIO/GVFS discovery of local SMB/SFTP/DNS-SD shares plus a built-in **Connect to Server...** dialog (`smb://`, `sftp://`, `ftp://`, `dav://`, `nfs://`).
  10. **Equalizer & DSP (`libtpp_eq.so` PipeWire LADSPA):** Dedicated panel icon for 10-band Winamp EQ & presets, ViPER DDC (`.vdc`), 4-channel True-Stereo FFT Convolver (`.irs`), native STFT Denoiser, Mono Downmix (`L+R`), and JamesDSP defaults import (zero background processes when disabled).

---

### 🌐 Multi-Language & RTL Layout (`~/.config/thunar-cpp/lang.ini`)

Thunar++ uses a zero-dependency INI translation system without requiring `gettext` or system locale packages:

* **Automatic Setup & Safe Upgrades:** On first launch, Thunar++ automatically generates `~/.config/thunar-cpp/lang.ini` containing all UI strings. When you upgrade to a newer version, your existing translations are preserved, a backup (`lang.ini.bak.<old_version>`) is saved, and any new keys are appended automatically.
* **How to Customize Translations:**
  1. Open `~/.config/thunar-cpp/lang.ini` in any text editor.
  2. Edit the right-hand side of any `Key=Translated Text` entry (keep the left-hand English key unchanged).
  3. Restart Thunar++ (`thunarcpp --reload`) to apply your changes across all windows and the desktop panel.
* **Right-to-Left (RTL) Support:** Edit the header on line 1 (`# version=1.0.41 keys=... layout=ltr`) to switch UI direction:
  * `layout=ltr` — Standard Left-to-Right layout (default).
  * `layout=rtl` — Forces full Right-to-Left GTK widget mirroring while keeping file system paths Left-to-Right.
  * `layout=auto` — Automatically switches to RTL when Arabic, Hebrew, Persian, or Urdu characters are detected in your translated values.

---

### 📦 Prebuilt Packages & Build Instructions

* **Ubuntu 22.04 / 24.04 / 26.04 & Debian 12 (`.deb`):** `sudo apt install ./thunarcpp_*_amd64_*.deb`
* **Fedora (`.rpm`):** `sudo dnf install ./thunarcpp-*-1.x86_64_fedora.rpm`
* **openSUSE (`.rpm`):** `sudo zypper install --allow-unsigned-rpm ./thunarcpp-*-1.x86_64_opensuse.rpm`
* **Arch Linux (`.pkg.tar.zst`):** `sudo pacman -U ./thunarcpp-*-x86_64.pkg.tar.zst`

```bash
cmake -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j
./build/thunarcpp --reload
```

#### CLI Options

| Flag | Description |
| :--- | :--- |
| `-d`, `--desktop` | Launch Desktop Mode (wallpaper icon grid + taskbar panel) |
| `--safemode` | Launch Desktop Mode with clean built-in defaults (skips user configs/services/plugins) |
| `-driveview`, `--driveview` | Open directly in `computer:///` Windows 7 Drive & Partition View |
| `-n`, `--new-window` | Open path in a new File Manager window |
| `-r`, `--reload` | Cleanly restart all running `thunarcpp` instances using the current binary |
| `--notify-relogin` | Show the post-install GTK3 re-login / reload notification dialog (`Cancel` / `Reload Now`) |
| `-w`, `--wallpaper <path>` / `--wallpaper=<path>` | Set desktop wallpaper image on startup |
| `-panel` / `-panel=<mode>` | Override panel mode (`auto`, `override`/`always`, `off`/`never`) |
| `--debug` | Print all GTK/GLib theme parsing and runtime warnings |
| `-V`, `--version` / `-h`, `--help` | Print version (`1.0.47`) or CLI help |

---

### ⌨️ Keyboard Shortcuts & Mouse Bindings

#### Navigation, Tabs & Split View

| Shortcut | Action |
| :--- | :--- |
| `Ctrl+N` | Open new File Manager window |
| `Ctrl+T` | Open new tab |
| `Ctrl+W` | Close active tab (or window if enabled on last tab) |
| `Ctrl+Tab` / `Ctrl+PageDown` | Next tab |
| `Ctrl+Shift+Tab` / `Ctrl+PageUp` | Previous tab |
| `Alt+1` – `Alt+9` | Switch to tab 1–9 (`Alt+9` selects last tab) |
| `Alt+Left` / `BackSpace` / `Mouse Back` | Back in history (right-click or hold Back button for history menu) |
| `Alt+Right` / `Shift+BackSpace` / `Mouse Forward` | Forward in history |
| `Alt+Up` | Go to parent folder (or exit inner archive folder) |
| `Ctrl+L` | Toggle editable Location / Path bar (`Tab` completes directory names) |
| `F5` | Refresh current folder (or **Copy** selected items to opposite pane in Split View) |
| `F6` | **Move** selected items to opposite pane in Split View |
| `F4` | Toggle Dual-Pane Split View |
| `Alt+S` | Switch active pane in Dual-Pane Split View |
| `Ctrl+F` / `F3` | Toggle Search & Date Filter bar |
| `Ctrl+H` | Toggle hidden files (`.*`) |
| `Escape` | Clear type-ahead jump / clear cut state / close active bar or popup |

#### File Operations & Selection

| Shortcut | Action |
| :--- | :--- |
| `Enter` / `Return` | Open selected file, folder, or archive |
| `F2` | Rename selected item (or open **Bulk Rename** when multiple items are selected) |
| `Ctrl+C` / `Ctrl+X` / `Ctrl+V` | Copy / Cut (with 45% ghosting) / Paste files |
| `Ctrl+Shift+C` | Copy selected full file path(s) to clipboard |
| `Ctrl+A` | Select all items |
| `Ctrl+S` | Select items matching wildcard pattern (e.g. `*.jpg`, `*.zip`) |
| `Ctrl+Shift+Space` | Toggle selection span (`⇄`) between first and last selected items |
| `Ctrl+Shift+N` | Create new folder |
| `Ctrl+M` | Create symbolic link (`Link to ...`) |
| `Ctrl+D` | Add current folder to GTK3 sidebar bookmarks |
| `Delete` | Move selected items to Trash |
| `Shift+Delete` | Permanently delete selected items |

#### View, Zoom & Panes

| Shortcut | Action |
| :--- | :--- |
| `Ctrl+1` | Icon View |
| `Ctrl+2` | Details View |
| `Ctrl+3` | Compact List View |
| `Ctrl++` / `Ctrl+=` / `Ctrl+Wheel Up` | Zoom in (`+16px`) |
| `Ctrl+-` / `Ctrl+Wheel Down` | Zoom out (`-16px`) |
| `Ctrl+0` | Reset zoom to `48px` (100%) |
| `Ctrl+P` | Toggle right-side File Preview Pane |
| `Ctrl+E` | Toggle Side Pane between `Places` and `Directory Tree` |
| `Ctrl+B` | Show or hide Side Pane |
| `F12` | Toggle integrated bottom shell terminal |
| `F1` | Open Settings -> Help, Shortcuts & About |

#### Desktop Mode & Taskbar Panel (`thunarcpp -d`)

| Shortcut / Action | Description |
| :--- | :--- |
| `Super` (Windows key) | Toggle Start Menu |
| `Super+E` | Open File Manager (`Home`) |
| `Super+R` | Open Windows-style Run command dialog (`sudo` supported) |
| `Super+D` / `Ctrl+Alt+D` | Toggle Show Desktop (minimize / restore all windows) |
| `Super+Arrow Keys` | Snap active window Left / Right / Maximize / Restore-Minimize (when enabled in Services) |
| `Ctrl+Alt+L` | Lock Screen |
| `Print` / `Alt+Print` | Capture full screen or active window screenshot (`~/Pictures/Screenshot`) |
| `Mouse Wheel` (on Window List) | Cycle through open windows (or through grouped app windows when hovering a grouped button) |
| `Arrow Keys` / `Shift+Arrows` | Navigate / multi-select icons on Desktop Grid |
| `Ctrl+Wheel` (on Desktop) | Scale Desktop icon size (`36px`–`96px`) |

### Recent Audio, Session & Drag-and-Drop Enhancements
- **Per-Route Headphone & Speaker Volume Memory**: Automatically saves and restores independent volume and mute levels when plugging/unplugging headphones (`panel.ini`), driven instantaneously by `pactl subscribe` with automatic sound-server reconnect and pure-ALSA fallback.
- **Bluetooth TWS / Headset Controls & Codec Switcher**: Connect/disconnect paired Bluetooth TWS devices directly from the taskbar Volume popup or Audio Mixer (`Output Devices`), auto-set TWS as default sink (moving active streams), toggle between **Music Mode (AAC)** and **Call Mic Mode (HFP)**, and configure **Preferred Bluetooth Codec**.
- **Left / Right Channel Balance (`L / R`)**: Unlock independent Left and Right channel volume sliders per output sink inside **Audio Mixer -> Output Devices**.
- **Compositor Auto-Hide Panel Fade**: Smooth 60 FPS opacity fade-in/out for the auto-hide desktop panel when `picom` or `xcompmgr` is active, with clean XEmbed system tray refresh.
- **Multi-WM Session & System Monitor Service Controls**: Toggle visibility of Disk & Network Activity Monitors in the panel right-click menu under **Desktop Properties -> Services -> System Monitor Service**, XDG `~/.config/autostart/*.desktop` support in `thunarcpp-xsession`, `systemd-logind` `PrepareForSleep` auto-lock on laptop lid close, and hardened `xfce4-terminal` cross-distro fallbacks.
- **Thunar/Windows Multi-Select Drag & Taskbar Hover-to-Raise**: Drag multiple selected files with a stacked item-count badge, cancel cleanly with `Esc`, drop files onto pinned Quick Launch icons to open with that app, hover dragged files over taskbar window buttons (450 ms) to raise target windows, reopen closed tabs (`Ctrl+Shift+T`), and verify hashes live in **Properties -> Checksums -> Compare**.

## Recent Improvements
- **Cross-Distro Multi-WM Session & Terminal Support:** Hardened `thunarcpp-xsession` for Ubuntu, Debian, Arch, Fedora, and Void with unified WM state tracking, EWMH readiness synchronization, multi-DE Polkit agent detection, UID-scoped logout cleanup, and automatic `xfce4-terminal --disable-server` handling in non-XFCE window managers.
- **Flicker-Free Auto-Hide Panel & Desktop:** Uses X11 `Always` backing store and `1px` off-edge sliding for instant, zero-redraw panel reveal with or without a compositor, plus in-place desktop Trash icon updates and reduced resident RAM usage.
- **Smoother Multi-Select & Drag-and-Drop:** Preserves multi-selection during `Ctrl+Drag` and `Shift+Drag`, adds drop-into folder highlighting across Icon, Compact, and Details views, displays multi-item drag count badges on the desktop, supports `Ctrl+Shift+V` paste-into-folder, and allows double-clicking empty space to go up.
- **Audio, Clock & Live Monitor Polish:** Asynchronous Bluetooth device discovery and unified codec switching (`AAC` / `SBC` / `Auto` / `HFP Mic`), tighter LED clock digit spacing, scroll-preserving NetMon refreshes, live operation filtering in DiskMon, and stripped Release binaries (`--gc-sections -s`).
