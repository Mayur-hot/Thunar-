## Thunar++ `v1.0.24`

### ✨ What's New in `v1.0.24`
* **Unified Single-Process Desktop & Full In-Process Windows:** All folder, Computer, and Trash windows opened from Desktop Mode (`-d`) run inside the same `thunarcpp` process with full toolbar, sidebar, search, and preview panes, safe `SIGINT`/`SIGTERM` cleanup, and atomic config merging.
* **Built-In Root Auth for `.deb` Installer, Auto Sleep, Presentation Mode & Browser Sleep Inhibit:** Uses Thunar++'s native GTK3 password dialog for `.deb` installations and `pkexec` Start Menu apps (`USER=root`, `HOME=/root`); adds RAM-only **Presentation Mode**, **Auto Sleep (5–60 min)** with proportional `xset dpms` screen-off, and D-Bus `ScreenSaver` / `PowerManagement.Inhibit` support for Opera/browsers.
* **Panel Right-Click Menu, Start Menu Arrow Navigation & Computer/Home Default Pins:** Adds `Task Manager (lxtask)`, `Show Desktop`, `Desktop Properties...`, and `Panel Preferences...` to the panel right-click menu, pins **Computer** & **Home** by default, and supports Up/Down arrow navigation in Start Menu search.
* **Computer View Sorting, DPI-Scaled Pie Charts & File Type Polish:** Sorts drives by Name/Size in `computer:///`, scales Drive View pie charts and desktop icons cleanly with DPI, preserves `obconf` Openbox titlebar themes and Preview Pane width, adds **Side Pane (Create Bookmark)** to **Send To**, makes Settings tables resizable, and displays human-readable file types and broken links.
* **Reserved Partition Filtering, Reliable `Super` Key & Sleep-Inhibit Power UI:** Hides EFI, MSR, and reserved FAT32/recovery partitions from Computer, Desktop, and Sidebar while pinning `Linux /` first; fixes Windows (`Super`) key Start Menu toggling across Desktop and open windows and adds `Super+E` to open File Manager (`Home`); enables **Auto Sleep** by default; and displays a compact **Sleep Inhibited By:** list with clean app names in the Power popup and OSD notifications.

### ✨ Previously in `v1.0.23`
* **Disk-Friendly RAM-First Settings Engine:** Coalesces dirty config/session edits (`settings.ini`, `session.ini`, `folder_prefs.ini`, `panel.ini`, `desktop.ini`, `desktop_grid.ini`) in RAM with a 60-second queued disk flush and content-diff `atomic_write_file()` skipping, plus clean `SIGTERM`/`SIGINT` exit flushes.
* **Universal Taskbar Progress Bars (Active Green, Paused Amber & Infinity Marquee):** Supports `com.canonical.Unity` D-Bus progress across Opera, Opera Developer, Firefox, Chrome, Chromium, Brave, Vivaldi, Edge, and Thunar++ transfers, plus a zero-dependency `~/Downloads` partial-file fallback with live percentage tooltips.
* **Built-In Audio/Video/EXIF Metadata, Preview Summaries & Openbox Rename Hardening:** Pure-C++17 ID3/FLAC audio tags, MP4/MOV/AVI video dimensions/duration, JPEG EXIF camera/date/ISO, active-folder & multi-selection Preview Pane summaries, Openbox inline/desktop rename fixes, `Prefer Dark Theme` startup persistence, and in-kernel `copy_file_range()` transfers.

### ✨ Previously in `v1.0.22`
* **Built-In Root Authentication, Custom Quick Launch Icon Gallery & Opera Progress Bars (`desktop_panel.cpp`):** Native GTK3 password prompt for Start Menu `pkexec`/`gksudo`/`sudo` apps (with automatic `NOPASSWD` bypass, `xhost` X11 forwarding, and 15-minute RAM-only session caching), right-click **Edit Shortcut...** on pinned panel apps with a searchable **Icon Gallery...** and thumbnail file browser, `_NET_WM_PID` external app pinning, **Lock Screen** placed above **Log Out...**, and `0%`–`99%` Opera download progress bars.
* **Openbox / Fluxbox Panel, Workspace Spinner & Cursor Theme Sync (`desktop_panel.cpp`, `desktop_props.hpp`, `desktop_grid.hpp`):** Live **Workspaces (1–8)** creation/deletion in **Panel Preferences**, Fluxbox/Openbox `USPosition` dock positioning, panel-inset desktop icon layout, low/high/low resolution wallpaper & OSD clamping, instant cursor theme switching (`Default` + custom themes), and system tray overlap fixes.
* **File Manager, Drive View & Archive VFS Fixes (`main.cpp`, `bulk_rename.hpp`, `file_transfer.hpp`, `drive_view.hpp`, `archive_vfs.hpp`, `properties.cpp`):** Overwrite guard on single rename, Details View **Type** column sorting, multi-tab zoom sync, per-file conflict prompts on folder merge, all-filesystem Drive View (`ext4`/`exFAT`/`FAT32`/`Btrfs`/`XFS`/`NTFS`), and `.tar.xz`/`.tar.bz2`/`.tar.zst` + PAX `'x'` archive fixes.

### ✨ Previously in `v1.0.21`
* **System-Wide Openbox DPI, Scale Presets & Proportional Desktop Icon Scaling (`desktop_props.hpp`, `desktop_grid.hpp`, `main.cpp`):**
  * Persisted `gtk-xft-dpi` to `~/.config/gtk-3.0/settings.ini` and merged `Xft.dpi` into X11 `xrdb` + `xrandr --dpi` + `openbox --reconfigure` so terminals (`xfce4-terminal`) and all X11/GTK3 apps scale immediately in Openbox.
  * Added a **Scale Preset** dropdown (`100%` to `200%` + `Custom`) synced with the fractional DPI spinner, proportional DPI scaling for desktop icons and grid cells, a **Desktop Icon Size** selector (`36px`–`96px`) in **General Settings**, and `Ctrl+Wheel` zoom persistence in `desktop.ini`.
* **Smart Computer vs. Home Panel Pinning, 7-Segment LED Battery & Clock Tooltip (`desktop_panel.cpp`, `main.cpp`):**
  * Distinguished **Computer Drive View** (`_TPP_LAUNCH_URI=computer:///` with `computer` PC icon and `-driveview` launch) from **Home / Thunar++** (`-n`) when pinning from the taskbar, and eliminated the 2-second pin/unpin auto-hide flicker.
  * Upgraded the panel battery percentage to a vertically centered **7-segment LED** Cairo readout (`85%` / `100%` / `AC`), added a full date & time tooltip on the LED clock, persisted and restored the active **Mouse Cursor Theme** (`~/.icons/default/index.theme` + `xrdb` + `Default` option), and standardized binary/package naming to `thunarcpp`.

### ✨ Previously in `v1.0.20`
* **Persistent Display Resolution, Live Fractional DPI & Openbox Packaging (`desktop_props.hpp`, `desktop_panel.cpp`, `main.cpp`, `CMakeLists.txt`):**
  * Saved screen resolution and fractional DPI (`0.5` step + **Default (96)** button) to `desktop.ini` with live `gtk-xft-dpi` / `xrandr` / `xsettings` updates and automatic `-d` startup restore.
  * Fixed Lock Screen mouse click handling when triggered from Start/Power menus with refined card spacing, scaled panel battery percentage font with panel row size, trimmed trailing clock date padding, fixed Windows 7 taskbar button widths, and added Desktop OSD network status notifications.
  * Fixed Openbox session logout via `/proc` detection, standardized the compiled binary name to `thunarcpp`, and configured CPack `.deb` packages to depend on `openbox` & `obconf` and auto-register `thunarcpp -d` in `/etc/xdg/openbox/autostart`.* **Version `1.0.21` Milestone:** Includes frosted-glass Lock Screen (`Ctrl+Alt+L` + Suspend auto-lock), auto-hiding Smart Pin shortcuts, `#1`/`#2` instance numbering, Opera/Vivaldi download progress bars, proportional panel icon scaling, and core hardening fixes.
* **Built-In Lock Screen (`Ctrl+Alt+L`), Suspend Auto-Lock & Smart Auto-Hiding Pins (`desktop_panel.cpp`):**
  * Added a zero-dependency fullscreen GTK3/X11 Lock Screen (`PTY /bin/su PAM` password check, live clock, darkened wallpaper backdrop, and X11 seat grab) accessible via **`Ctrl+Alt+L`**, the Power menu, Start Menu, and Leave Session dialog, plus automatic locking right before **Suspend**.
  * Pinned panel shortcuts now auto-hide while the app is open (with OSD pin/unpin toasts and `StartupWMClass` matching), multiple open windows are numbered `#1`, `#2`, ..., all panel/tray icons scale proportionally with panel row size, and Opera/Vivaldi downloads show live taskbar progress bars.
* **Screenshot Panel Plugin, Global `PrintScreen` Hotkey & Floating Thumbnail Toast (`desktop_panel.cpp`):**
  * Added a built-in **Screenshot Tool** plugin to the desktop panel (`camera-photo-symbolic`) and global **`PrintScreen`** (full screen) / **`Alt+PrintScreen`** (active window) hotkeys that save timestamped PNGs to `~/Pictures/Screenshot/`, copy to the clipboard, and display a floating notification toast with **Open Image** and **Open Folder** buttons.
* **Merged Favorites & Collapsible Categories Start Menu (`desktop_panel.cpp`, `desktop_panel.hpp`):**
  * Combined **Favorites** (persisted in `panel.ini`) and collapsible `.desktop` **Categories** into a unified 2-column Start Menu with live right-click **Add/Remove Favorites** & **Pin to Panel**, global search across all categories, and borderless Start Menu alignment in both Windows 7 and Windows 11 styles.
* **60-FPS Resizable File Preview Pane (`main.cpp`, `app_state.hpp`, `drive_view.hpp`, `xfce_integration.hpp`):**
  * Made the right-side File Preview Pane draggable with a `GtkPaned` splitter (saving width to `settings.ini`) and upgraded the preview surface to a 60-FPS Cairo canvas so images and Drive View pie charts scale smoothly up and down as you resize.
* **Zero-Hang X11 Input, Async Desktop Thumbnails & Non-Blocking I/O Hardening (`desktop_panel.cpp`, `desktop_grid.hpp`, `file_transfer.hpp`, `recursive_search.hpp`, `properties.cpp`, `context_menu.cpp`, `drive_view.hpp`, `uca_and_plugins_ui.hpp`, `archive_vfs.hpp`, `desktop_props.hpp`, `main.cpp`):**
  * Hardened X11 `GrabModeSync` key grabs and NumLock/CapsLock hotkey masking, guaranteed pointer ungrab when windows close mid-drag, synchronized `/bin/su` PAM password prompt reading via `poll()`, and eliminated taskbar/panel memory leaks.
  * Moved desktop image thumbnail decoding, `FileTransferManager` Unity D-Bus progress updates, and XFCE4 `xdg-mime`/`update-desktop-database` commands off the UI thread, guarded `statvfs()` and recursive search against symlink loops and `/gvfs` stalls, added weak-pointer safety to Properties checksums, and added POSIX PAX `'x'` path support for `.tar` archives.
* **Persistent Brightness & Touchpad Settings, Session-Aware WM Settings & Zero-Lag UI Polish (`desktop_panel.cpp`, `desktop_props.hpp`, `archive_vfs.hpp`, `main.cpp`, `desktop_grid.hpp`, `win7_theme.hpp`):**
  * Persisted backlight brightness and touchpad state in `panel.ini` with startup restore; added Fluxbox style sync and session-aware WM settings buttons (`xfwm4-settings`, `obconf`, or Fluxbox style picker) in **Desktop Properties -> Appearance**; added async `nmcli` Wi-Fi editor loading, `AT_STATX_DONT_SYNC` + `/gvfs/` non-blocking guards, cached desktop thumbnails, Start Menu category/app hover highlights, `Enter`-to-launch top search matches, clock resize fixes, Quick Launch deduplication + `WM_CLASS` matching, and POSIX thread-safe archive subprocess execution.

### ✨ Previously in `v1.0.17`
* **Smart Pinned Apps, Live Start Menu Reload & 32-Bit ARGB System Tray (`desktop_panel.cpp`, `win7_theme.hpp`, `main.cpp`):**
  * Left-clicking a pinned Quick Launch icon focuses/minimizes its running window (prioritizing the active instance when multiple windows are open) with a bottom running/active indicator bar in both **Windows 7** and **Windows 11** panel styles; middle-click or right-click **Open New** launches a new window.
  * Added a **Reload Applications** refresh button in the Start Menu with background `.desktop` pre-warming, 32-bit ARGB visual support on `_NET_SYSTEM_TRAY_S<n>` with live `GtkSocket` preservation across panel rebuilds, and automatic `XDG_CURRENT_DESKTOP=XFCE` fallback in Desktop Mode (`-d`) for Openbox tray applets (`blueman-applet`, `nm-applet`).
* **Performance & Stability (`desktop_panel.cpp`, `main.cpp`, `properties.cpp`, `desktop_props.hpp`):**
  * Switched panel DBus initialization to non-blocking async `g_bus_get()`, added lazy `make_icon_label()` wrapping in Details/Compact views, optimized folder size scans with `statx(..., AT_STATX_DONT_SYNC)`, fixed recursive search Details columns, and made Openbox `rc.xml` theme updates symlink-safe.

### ✨ Previously in `v1.0.16`
* **KDE-Style Leave Session Dialog, Detached App Spawning & Panel Preferences (`desktop_panel.cpp`, `desktop_panel.hpp`, `context_menu.cpp`, `main.cpp`):**
  * Added a 4-option KDE-style **Leave Session** confirmation dialog (**Log Out**, **Suspend**, **Restart**, **Shut Down**) with a 30-second countdown across the Start Menu, Power menu, and Desktop Computer icon.
  * Launched Start Menu, Quick Launch, and file-manager apps in detached `setsid()` sessions so open windows stay running when Thunar++ exits.
  * Updated **Panel Preferences** with a two-column layout (`Windows 7` / `Windows 11` styles, **Show battery percentage** toggle, and full plugin list), OSD volume notifications, solid non-blinking LCD clock colons, Quick Launch right-click menus (`Open New` / `Unpin`), one-time active Wi-Fi scan when disconnected, and `XDG_DATA_DIRS` + `Exec` Start Menu search.
* **Window Manager Decoration Sync & POSIX Archive Stability (`desktop_props.hpp`, `archive_vfs.hpp`, `bulk_rename.hpp`):**
  * Synced window border themes across `xfwm4`, MATE `Marco`, and `Openbox` (`rc.xml` + `openbox --reconfigure`) from **Desktop Properties -> Appearance**, replaced worker-thread `GSubprocess` calls with POSIX `pipe2`/`fork`/`execvp` for crash-free `.tar.xz` browsing, and added pre-rename disk conflict checks in **Bulk Rename**.
* **LXAppearance-Style Appearance Tab in Desktop Properties (`desktop_props.hpp`, `win7_theme.hpp`):**
  * Added a 4th **Appearance** tab to **Desktop Properties** for switching **Window / Panel Theme** (`Windows 7 Aero Light/Dark` or `System Default`), **GTK3 Widget Theme**, **Icon Theme** (with live 4-icon preview), **Mouse Cursor Theme**, and **Prefer Dark Variant** with instant live updates and XFCE `xsettings` persistence.
* **Built-In `nm-applet`-Style Wi-Fi & DNS Connection Manager (`desktop_panel.cpp`):**
  * Standalone Wi-Fi & Network Manager popup with live Linux signal-strength icons, active Rescan, security lock badges, Disconnect button, and a full **Edit Connection** dialog (Password, Auto-Connect, Automatic DHCP vs. Manual Static IPv4, Custom DNS Servers, and Forget Network).
* **Smooth Per-Workspace Windows 7 Taskbar & Touchpad Toggle (`desktop_panel.cpp`, `win7_theme.hpp`):**
  * Event-driven X11 taskbar (`_NET_ACTIVE_WINDOW` / `_NET_CLIENT_LIST` / `_NET_CURRENT_DESKTOP`) with per-workspace window filtering, `_NET_WM_ICON_GEOMETRY` per-window minimize animation targets, zero-shift bottom accent active highlight, reordered default plugins (**Wi-Fi** before **Power**, **Workspace Switcher** before **Clock**), and an **Enable Touchpad** toggle in the Power menu.
* **Performance, Memory Safety & Atomic Config Hardening (`main.cpp`, `archive_vfs.hpp`, `file_transfer.hpp`, `properties.cpp`, `uca_and_plugins_ui.hpp`):**
  * Frozen GObject model notifications and precomputed UTF-8 collate keys for 3x–5x faster large-folder loading, async volume/network polling, POSIX `/proc` scanning, atomic temp-file + rename saves for `settings.ini` / `uca.xml` / `bookmarks` / `desktop_grid.ini`, and 60+ memory/X11/archive safety fixes.

### ✨ What's New in `v1.0.15`
* **Global Windows (`Super`) Key Start Menu Toggle & Bottom Search Bar (`desktop_panel.cpp`):**
  * Press `Super_L` / `Super_R` anywhere on the desktop to toggle the Start Menu open/closed, type immediately into the bottom-anchored search bar, and hit `Enter` to auto-launch when narrowed to a single match.
  * Configurable **Start Button** display in **Panel Preferences** (`Icon Only` default with scaled icon, `Icon + Text`, or `Text Only`).
* **Drag-and-Drop Reordering for Taskbar Windows & Quick Launch Apps (`desktop_panel.cpp`, `win7_theme.hpp`):**
  * Rearrange open window buttons and pinned Quick Launch icons directly on the panel with live blue drop-guide indicators, plus unified centered **Windows 11** dock layout (`Start + Quick Launch + Taskbar + Tray + Clock`) and 0px corner-flush **Show Desktop** strip.
* **Windows 7 / KDE Taskbar Progress Bars (`desktop_panel.cpp`, `file_transfer.hpp`):**
  * Listens for `com.canonical.Unity.LauncherEntry` D-Bus progress signals from web browsers (Chrome, Chromium, Firefox, Brave, Edge) and Thunar++ copy/move operations to render live green progress bars inside taskbar window buttons.
* **GNOME-Style Screen Brightness Slider & Session Logout (`desktop_panel.cpp`):**
  * Control hardware backlight (`systemd-logind` D-Bus `SetBrightness` + sysfs + `brightnessctl`/`xrandr` fallback) and session-aware **Log Out** directly from the Power/Battery menu.
* **Default File Preview Pane, Cross-Process Desktop Paste & Hardening (`xfce_integration.hpp`, `main.cpp`, `context_menu.cpp`, `archive_vfs.hpp`):**
  * Enables the right-side File Preview Pane by default, supports cross-process clipboard Paste onto the Desktop, renders theme-matched X11 `Pixmap` tray backgrounds, and adds non-blocking `/gvfs/` guards and corrupt-archive protections.

### ✨ Previously in `v1.0.14`
* **Built-In XFCE4 / Windows 7 & Windows 11 Desktop Panel (`desktop_panel.hpp` / `desktop_panel.cpp` & `-panel=auto|override|off`):**
  * Supports **Windows 7 (Classic Left)** and **Windows 11 (Centered Taskbar & Start)** styles, **Auto-Hide**, and horizontal or vertical (`Bottom`/`Top`/`Left`/`Right`) placement in **Panel Preferences** (`~/.config/thunar-cpp/panel.ini`).
  * Includes **Start Menu**, **Places Menu**, **Quick Launch Apps** (right-click any app in Start Menu or taskbar to Pin/Unpin), **Window Buttons** (`_NET_WM_ICON` app icons, middle-click close, Windows-style right-click menu), **32-bit RGBA System Tray** (XEmbed, Java AWT `SystemTray`, and `snixembed`), **Volume Controller** (slider, scroll-wheel, middle-click mute), optional **CPU & RAM Monitor**, **Power / Battery Manager**, **7-Segment LCD Clock** (with `A`/`P` indicator, optional date, Calendar popup, and right-click **Date & Time Settings** with NTP sync & live 12H preview), and a **4px Show Desktop** edge strip.
  * Automatically activates in Desktop Mode (`-d`) when no external panel (`xfce4-panel`, `tint2`, `lxpanel`, `polybar`, etc.) is running—or overrides existing panels via **`-panel=override`**.
  * Includes built-in **Start Menu & Places** (Whisker-style searchable app launcher + Places + Log Out), **Window Buttons** (taskbar with app icons, active state, and middle-click close), **Separator**, **X11 System Tray**, **Volume Controller** (slider + mute + scroll-wheel control), **Power / Battery Manager**, **7-Segment LCD Digital Clock** (`12-Hour AM/PM` default or `24-Hour` + Calendar popup), and a **5px Windows-style Show Desktop edge strip**, fully customizable in **Panel Preferences** (`~/.config/thunar-cpp/panel.ini`) and theme-synced with Windows 7 Aero Light/Dark.
* **Writable Archive Support for `.zip`, `.tar`, and `.tar.gz` / `.tgz` (`archive_vfs.hpp`):**
  * Add files/folders via **Drag & Drop** or **Paste (`Ctrl+V`)**, create folders inside archives, and delete entries (`Delete` key or right-click **Delete from Archive**) with atomic `.tar.gz` re-packing, Zip-Slip path sanitization, and 128 KB streaming `zlib` extraction.
* **Desktop Session Detection & Computer Icon Logout (`context_menu.cpp`):**
  * Zero-fork `/proc` session detector recognizing **XFCE**, **Openbox**, **Fluxbox**, **LXDE**, **MATE**, and **i3**, adding a session-aware **Logout...** action to the Desktop **Computer** icon context menu and clamping desktop icon drags inside screen bounds (`desktop_grid.hpp`).
* **Tab Switch, Sidebar Sync & Stability Hardening (`main.cpp`, `properties.cpp`, `drive_view.hpp`):**
  * Fixed GTK3 `switch-page` timing so titlebar tab highlights, window titles, and sidebar selections stay synchronized across tabs and split panes; hardened `close_window_on_last_tab`, background Properties poll timers, and `EINTR`/unreadable-file checksum reporting.

### ✨ Previously in `v1.0.13`
* **Built-In `.deb` Package Installer (`deb_installer.hpp`) & In-Place `.deb` Browsing:**
  * Double-click any `.deb` package to browse **`DEBIAN/`** control metadata alongside the installed filesystem payload (`usr/`, `etc/`, etc.), and click **Install Package...** (in the archive banner or right-click menu) to install via a native GTK3 `apt-get` dialog with live progress bar and auto-scrolling log.
* **Async Archive Loading, 4-Archive LRU Cache & `.tar.xz`/`.tar.zst` Support:**
  * Large `.tar.xz`, `.tar.bz2`, `.tar.zst`, `.deb`, `.7z`, and `.squashfs` archives now index asynchronously off the UI thread with a 4-slot LRU cache and `O(1)` `.zip` entry previews.
* **Linux Shortcut Emblems, 4-Line Labels & Dynamic Chrome-Style `+` Tab Button:**
  * Overlays standard **`emblem-symbolic-link`** arrows on file/folder symlinks (including Desktop Mode), wraps long filenames cleanly across **4 lines** with `...` ellipsis, and positions the `+` new tab button dynamically right after the last tab.
* **Fast POSIX Directory Size Scanner & Smart Multi-Properties Icons:**
  * Uses single-syscall `fdopendir`/`fstatat` with `(dev, ino)` hardlink deduplication for faster folder size calculation and displays folder, file, or composite folder+file icons in multi-item Properties.

### ✨ Previously in `v1.0.12`
* **Windows 7 Drive & NTFS Partition View (`-driveview` / `computer:///`):**
  * Displays **`Linux /`** alongside Windows-style **`(C:)`, `(D:)`, `(E:)`...** NTFS partitions with used-space progress bars (turning red at ≥ 90%), right-click Mount/Unmount/Properties, and a Cairo used/free pie chart in the Preview Pane (`Ctrl+P`).
* **In-Place Read-Only Archive VFS (`archive://`) & Built-In `.deb` Installer:**
  * Browse `.zip`, `.tar`, `.tar.gz`, `.tgz`, `.tar.xz`, `.tar.bz2`, `.tar.zst`, `.deb` (`DEBIAN/` metadata + installed filesystem tree), `.7z`, `.iso`, `.rar`, and `.squashfs` / `.sb` archives asynchronously inside tabs with a 4-archive LRU cache, breadcrumb navigation, text/image previewing, single-item extraction on open, one-click **Extract All...**, and a built-in GTK3 **Install Package...** dialog (`apt-get` progress bar & live log).
* **Dual-Pane Split View (`F4`) & `Alt+S` Pane Switcher:**
  * Preserves the active pane's tabs and any pinned tabs when closing Split View, keeps titlebar tab names and window titles synced, and adds `Alt+S` to jump focus between Pane 1 and Pane 2.
* **Stability, OverlayFS & Performance Hardening:**
  * Zero-fork `/run/udev/data` filesystem detection, O(1) `st_dev` mount-boundary and trash fast-paths, and real backing partition capacity detection on live/overlayfs boots.

### ✨ Previously in `v1.0.11`
* **Opera/Chromium-Style Titlebar-Mixed Tabs (`GtkHeaderBar`):**
  * Integrated browser-style tabs directly into the window titlebar with horizontal wheel scrolling, drag-to-reorder, middle-click close, right-click pin/close menu, file drag-and-drop onto tabs with 450ms hover-to-switch, and automatic dual-pane active tab syncing in Split View (`F4`).
* **Smart External/NTFS/USB Partition Delete Handling (`can_trash_path`):**
  * Automatically detects drives and partitions that do not support Freedesktop Trash (NTFS, FAT32, exFAT, USB mounts) with `st_dev` caching, prompting for **Permanent Delete** instead of copying across partitions.
* **Per-Folder & Per-View Scroll Position Memory & Split-Pane Session Restore:**
  * Preserves vertical scroll positions per directory and view mode (`Icon`, `Details`, `Compact`), restores open/pinned tabs across both primary and secondary split panes in `session.ini`, and caches `uca.xml` selection metadata.

---

## Features

* **Desktop Mode (`-d` / `--desktop`):** Windows 7-style interactive desktop icon grid (`~/Desktop`) with persistent `(col, row)` coordinates (`desktop_grid.ini`), live drag-and-drop grid snap guides, cached wallpapers (`Center`, `Stretch`, `Fit`), volume mount/eject, and **Desktop Properties** (*Backgrounds*, *Display* `xrandr` + 10s auto-revert, *General Settings* + Aero themes).
* **Views, Titlebar Tabs, Side Panel & Split View:** Icon (`Ctrl+1`), Details (`Ctrl+2`), and Compact (`Ctrl+3`) views with per-folder View/Sort memory (`folder_prefs.ini`), viewport-lazy `tumblerd` thumbnails, titlebar-mixed tabs (`Ctrl+T`, `Ctrl+W`, `Ctrl+Tab`, `Alt+1..9`), Places/Directory Tree (`Ctrl+E`/`Ctrl+B`), File Preview (`Ctrl+P`), and Dual-Pane Split View (`F4`, `Alt+S`, `F5` Copy, `F6` Move).
* **Archive Browsing, `.deb` Installer & Search:** Async `archive://` virtual filesystem (`.zip`, `.tar*`, `.deb`, `.7z`, `.iso`, `.rar`, `.squashfs`/`.sb`), built-in `.deb` GUI package installer, Linux `emblem-symbolic-link` shortcut arrows, 4-line symbol-aware icon labels, centered search bar (`Ctrl+F`/`F3`) with date filters, Select/Filter by Pattern, 128 KB POSIX sequential I/O (`POSIX_FADV_SEQUENTIAL`) Copy/Move engine, inline & atomic two-phase Bulk Rename, `~/.config/Thunar/uca.xml` editor, `Send To` targets, `thunarx-3` `.so` plugins, and one-click XFCE4 replacement.

---

## Dependencies (Ubuntu / Debian)

    sudo apt update
    sudo apt install -y cmake build-essential pkg-config zlib1g-dev libgtk-3-dev libglib2.0-dev libthunarx-3-dev

---

## Build, Install & Run (CMake)

    # Fast parallel Release build (-O2, produces build/thunarcpp)
    cmake -B build && cmake --build build -j

    # Size-optimized LTO release build (-Os -flto=auto)
    cmake -B build-rel -DCMAKE_BUILD_TYPE=MinSizeRel && cmake --build build-rel -j

    # Unstripped AddressSanitizer + UBSan debug binary
    cmake -B build-dbg -DCMAKE_BUILD_TYPE=Debug && cmake --build build-dbg -j

    # Install system-wide to /usr/local/bin/thunar-cpp (or pass -DCMAKE_INSTALL_PREFIX=/usr)
    sudo cmake --install build

    # Build a size-optimized LTO .deb package for Ubuntu / Debian
    cmake -B build-deb -DCMAKE_BUILD_TYPE=MinSizeRel -DCMAKE_INSTALL_PREFIX=/usr
    cmake --build build-deb -j
    cpack --config build-deb/CPackConfig.cmake -B build-deb
    sudo apt install ./build-deb/thunarcpp_*.deb

    # Run File Manager, Drive View, or Desktop Mode
    ./build/thunarcpp
    ./build/thunarcpp -driveview
    ./build/thunarcpp -d --wallpaper=/usr/share/backgrounds/warty-final-ubuntu.png

---

## Command-Line Options

| Flag | Description |
| :--- | :--- |
| `-d`, `--desktop` | Launch in Desktop mode (`~/Desktop` icon & wallpaper manager) |
| `-driveview`, `--driveview` | Open directly in Windows 7 Drive & NTFS Partition View (`computer:///`) |
| `-w`, `--wallpaper <file>` | Set the wallpaper image when starting in Desktop mode |
| `-panel=<mode>` | Desktop panel mode (`auto`, `override`, or `off`) when running `-d` |
| `-n`, `--new-window` | Open directories in a new window instead of reusing an existing instance |
| `-V`, `--version` | Print `Thunar++ 1.0.24` and exit |
| `-h`, `--help` | Show CLI usage |

---

## Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `F1` | Open **Help**, **Keyboard Shortcuts**, **Features** & **About** dialog |
| `Ctrl+1` / `Ctrl+2` / `Ctrl+3` | Switch to **Icon** / **Details** / **Compact** view |
| `Ctrl++` / `Ctrl+-` / `Ctrl+0` | Zoom in / Zoom out / Reset zoom (or `Ctrl` + Mouse Wheel) |
| `Ctrl+E` / `Ctrl+B` / `Ctrl+P` | Switch Places/Tree side panel / Show-hide side panel / Toggle File Preview pane |
| `Ctrl+F` / `F3` / `Ctrl+L` | Toggle search & date filter bar / Toggle editable location bar (`Tab` completion) |
| `Ctrl+T` / `Ctrl+W` / `Ctrl+N` | New tab / Close tab / Open new window |
| `Ctrl+Tab` / `Alt+1..9` | Cycle tabs forward/backward (`Ctrl+Shift+Tab`) or jump directly to tab 1–9 |
| `F4` / `Alt+S` | Toggle dual-pane split view / Switch focus between Pane 1 and Pane 2 |
| `F5` / `F6` | Copy across split panes (or Refresh) / Move across split panes |
| `Ctrl+Shift+N` / `F2` | Create new folder / Inline or Bulk Rename |
| `Ctrl+A` / `Ctrl+S` / `Ctrl+Shift+Space` | Select all / Select by wildcard pattern / Toggle selection span (`<=>`) |
| `Ctrl+X` / `Ctrl+C` / `Ctrl+V` | Cut / Copy / Paste items |
| `Ctrl+M` / `Ctrl+D` / `Ctrl+H` | Create symbolic link / Add bookmark / Toggle hidden files |
| `Alt+Left` / `Alt+Right` / `Alt+Up` | Back / Forward / Parent directory (also `BackSpace` & Mouse Buttons 8/9) |
| `Delete` / `Shift+Delete` | Move to Trash / Permanently delete |
| `Type Any Characters` | Instant type-ahead jump-to-file (`Esc` or 1.2s timeout resets) |

| `PrintScreen` / `Alt+PrintScreen` | Capture full screen or active window PNG to `~/Pictures/Screenshot/` (Desktop Mode) |
| `Super+E` | Open File Manager (`Home`) globally (Desktop Mode) |
| `Ctrl+Alt+L` | Lock desktop screen with password prompt (Desktop Mode) |

---

## Configuration & State Files

Thunar++ reads existing XFCE4 / GTK3 settings automatically and stores its state under `~/.config/thunar-cpp/`:

| Path | Purpose |
| :--- | :--- |
| `~/.config/thunar-cpp/settings.ini` | Window size, LRU cache limit, columns, debug throttle, and toolbar layout |
| `~/.config/thunar-cpp/desktop.ini` | Desktop Mode wallpaper, scaling mode (`fit`/`stretch`/`center`), icon alignment, and Aero theme |
| `~/.config/thunar-cpp/desktop_grid.ini` | Persistent `(col, row)` grid coordinates for every desktop icon |
| `~/.config/thunar-cpp/panel.ini` | Built-in desktop panel position, row size, 12h/24h LCD clock format, and plugin layout |
| `~/.config/thunar-cpp/folder_prefs.ini` | Per-folder View mode and Sort order overrides |
| `~/.config/thunar-cpp/session.ini` | Open and pinned tabs (across both split panes) restored on startup |
| `~/.config/thunar-cpp/sendto.conf` | Custom **Send To** menu targets (`desktop_link`, `bluetooth`, `mail`, `folder`, `command`) |
| `~/.config/thunar-cpp/disabled_plugins.txt` | List of disabled `thunarx-3` `.so` extensions |
| `~/.config/Thunar/uca.xml` | Standard Thunar User Custom Actions XML (compatible with XFCE Thunar) |
| `~/.config/gtk-3.0/bookmarks` | Standard GTK3 sidebar bookmarks |

---

## Replacing Default XFCE4 File Manager & Desktop

1. Open **Settings** (gear icon on the toolbar) -> **XFCE4 Integration**.
2. Toggle **Install Application Menu Launcher (`.desktop`)** to add Thunar++ to your application menu.
3. Toggle **Use Thunar++ as Default XFCE4 File Manager** to register `thunar-cpp.desktop` for `inode/directory` and `xfce4/helpers.rc`.
4. Toggle **Use Thunar++ as Default XFCE4 Desktop** to replace `xfdesktop` immediately and across XFCE4 logins.

## Media & Rename Updates
- Embedded `mpv` preview pane (falls back to icons/metadata without `mpv`), sort-aware playlists, auto-selection on prev/next, and external `mpv` handoff.
- Inline rename error dialogs, `.desktop` `Name=` sync, `.tar.*` selection, and post-rename selection restore.

### Recent Updates (v1.0.24)
- **Embedded `mpv` Preview Pane (`media_preview.hpp`):** Inline X11 `--wid` video/audio playback with seekbar, sort-aware folder playlists, automatic file-view selection on Prev/Next, persistent `/misc-media-autoplay` toggle, external `mpv` handoff, and graceful fallback when `mpv` is absent.
- **Desktop & Panel Polish:** `systemd-inhibit` + DPMS Presentation Mode lock, `Super`/`Super+E`/`Super+D`/`Ctrl+Alt+D` root keygrabs with automatic Openbox `rc.xml` conflict cleanup, uncomposited XEmbed System Tray visual matching, live `timedatectl` NTP state detection, saved Wi-Fi profile listing, and centered Desktop OSD pill.
- **File Manager & Drive View:** Native multithreaded image thumbnailing (removing `tumblerd`), centered Preview Pane layout, 2× supersampled Drive View pie chart, guarded single-flight volume mounting, `app://` sidebar application shortcuts, and inline rename error dialogs + `.desktop` `Name=` sync + post-rename selection restore.
- **Build Workflow:** `RelWithDebInfo` default for fast incremental testing; `MinSizeRel` (`-Os -flto=auto` + strip) for `.deb` packaging.
