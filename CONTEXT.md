# Project Context & Architecture: Thunar++ (`thunar-cpp` v1.0.52)

## Overview
**Thunar++** (`thunarcpp` / `thunar-cpp`) is a lightweight, high-performance **C++17 / GTK3 / GIO** file manager, desktop icon & wallpaper shell, taskbar panel, and multi-WM X11 session (`thunarcpp-xsession`) for Ubuntu/Debian and multi-distro X11 setups. It persists all configuration in plain-text INI/XML files under `~/.config/thunar-cpp/` without touching stock `~/.config/Thunar/` or XFCE configs.

---

## Core Architecture & Module Map

### 1. Application Core & Views
* **`main.cpp`**: Entry point (`v1.0.52`), CLI flags (`-d`/`--desktop`, `-n`/`--new-window`, `-r`/`--reload`, `-driveview`, `-w`/`--wallpaper`, `-panel=<auto|override|off>`, `--safemode`, `--debug`, `--diskmon-helper`, `--notify-relogin`), single-instance `GApplication` routing, titlebar-mixed tab management, dual-pane split view (`F4`), viewport-lazy thumbnail decoding, and `dir_fd`-relative `statx` directory loading.
* **`app_state.hpp`**: Central `AppState` and `TabContext` structs, list-store column enum (`COL_PIXBUF` through `COL_HAS_THUMB`), and LRU directory cache structures.
* **`xfce_integration.hpp`**: Dependency-free `ThunarConfig` (`~/.config/thunar-cpp/settings.ini`), `DebouncedDiskFile` atomic persistence, `openbox_rc_path()` / `write_openbox_rc()` (with `xmllint` validation), terminal detection (`installed_terminals()`, `build_terminal_exec_cmd()`), and `scan_running_proc_comms()`.
* **`i18n.hpp`**: Auto-generated plain-text dictionary (`~/.config/thunar-cpp/lang.ini`, `kLangVersion = "1.0.50"`) with automatic backup/upgrade migration and UTF-8 Hebrew/Arabic RTL script detection.
* **`win7_theme.hpp`**: Built-in Windows 7 Aero Light (`win7`), Windows 7 Aero Dark (`win7_dark`), and System Default (`system`) GTK3 CSS themes.

### 2. Desktop Shell, Panel & Multi-WM Session
* **`desktop_grid.hpp`**: `Win7DesktopGrid` managing `~/Desktop` icons, virtual items (*Computer*, *Home*, *Trash*, mounted/unmounted drives), drag-and-drop placement, rubberband selection, arrow-key grid navigation, and shadow-excluded (`thunarcpp-osd`), panel-aware OSD notifications.
* **`desktop_panel.hpp` / `desktop_panel.cpp`**: Bottom taskbar panel (`auto`, `override`, `off` modes) supporting Windows 7 and Windows 11 layouts, Start Menu with customizable user picture (`~/.face` or custom image with circular avatar crop) & Linux theme icon picker, live app search & pinned items, Quick Launch shortcuts, EWMH taskbar window list (with optional icon-only mode), workspace switcher, System Monitor widget (CPU, RAM, auto-detected Intel `i915`/AMD/NVIDIA GPU, Disk, Network) + 5-trace Activity Graph, Audio/Bluetooth mixer, Brightness/Night Light/Power profile controls, and system tray.
* **`desktop_props.hpp`**: *Desktop Properties* dialog (*Wallpaper & Icons*, *Appearance & Themes* with live GTK/Icon/Cursor/WM theme gallery & XRandR resolution/DPI controls, and *Services*).
* **`session_dialogs.hpp`**: Full-screen Lock Screen (`forkpty` + `su` password verification, multi-monitor shield windows, Caps Lock warning) and KDE-style *Leave Session* dialog with 30-second auto-countdown and active TTY detection.
* **`thunarcpp-xsession.in` & `thunarcpp-xsession.desktop.in`**: Standalone X11 session script launching `thunarcpp -d` alongside Openbox, IceWM, or Fluxbox, running `/etc/xdg/autostart` + `~/.config/autostart` entries, starting a PolicyKit agent, using a zero-polling `wait` supervisor loop, persistent Bluetooth tray autostart masking (`blueman.desktop`), delayed compositor startup, and isolated WM configs under `~/.config/thunar-cpp/wm/{openbox,icewm,fluxbox}`.

### 3. Virtual Filesystems, Drive View & File Operations
* **`drive_view.hpp` / `drive_view.cpp`**: `computer:///` Windows 7 style drive & NTFS partition view with `statvfs` capacity bars and Cairo used/free pie chart in the Preview Pane.
* **`archive_vfs.hpp` / `archive_vfs.cpp` & `archive_ui.hpp`**: In-place `archive://` browsing for `.zip`, `.tar*`, `.deb`, `.7z`, `.rar`, `.iso`, and `.squashfs`/`.sb`, plus writable archive operations (`.zip`, `.tar`, `.tar.gz`/`.tgz`) and async extraction/compression.
* **`deb_installer.hpp`**: Built-in `.deb` metadata inspector and `pkexec apt-get install` GUI wrapper.
* **`file_transfer.hpp` / `file_transfer.cpp`**: Background worker thread using `copy_file_range` + 128 KB POSIX I/O, conflict resolution dialog (*Overwrite/Merge*, *Rename*, *Skip*, *Cancel*), job queue, and debug speed throttling (`1–1024 KB/s`).
* **`bulk_rename.hpp`**: Atomic two-phase bulk renamer with rollback protection and `ThunarxRenamer` support.
* **`recursive_search.hpp`**: Generation-counted async recursive file/folder search with `DevInoKey` cycle prevention and `statx` `MTIME`/`BTIME` date filtering.
* **`properties.cpp` & `metadata.hpp`**: Single/multi-item Properties dialog with async `statx` directory sizing, `chmod` permissions editor, MD5/SHA-1/SHA-256 checksum verifier, and zero-dependency binary header parsers for PNG/BMP/JPEG/SVG dimensions, JPEG EXIF, WAV/MP3/FLAC audio tags, and AVI/MP4 video metadata.
* **`context_menu.cpp`, `bookmarks_and_openwith.hpp`, `sendto.hpp`, `uca_and_plugins_ui.hpp`, `thunarx_host.hpp/.cpp`**: Context menus, GTK3 bookmarks, MIME Open-With chooser, Send To targets, isolated `~/.config/thunar-cpp/uca.xml` custom actions, and opt-in `dlopen` `libthunarx-3` plugin host (`service_thunarx`).

### 4. Opt-In Modular Services (Disabled by Default)
All 13 modular services are stored in `~/.config/thunar-cpp/desktop.ini` and disabled by default:
1. **Window Manager Switcher (`wm_switcher_service.hpp`)**: Live switching between `openbox`, `icewm`, and `fluxbox` via isolated configs in `~/.config/thunar-cpp/wm/` (`--config-file`, `ICEWM_PRIVCFG`, `-rc`) without modifying user WM configs.
2. **Spotlight Wallpaper Service (`main.cpp` & `desktop_props.hpp`)**: Rotates wallpapers on login, on `GNetworkMonitor` online connect, or on demand from `local`, `bing`, `custom1` (`service_spotlight_custom_url`), `custom2` (`service_spotlight_custom_url2`), or `mix` sources (`service_spotlight_cache_max`, default `10`, range `10–50`).
3. **Window Compositor Service (`compositor_service.hpp`)**: Live `picom` / `xcompmgr` / custom compositor backend with visual presets.
4. **Aero Window Snapping (`window_snap_service.hpp`)**: Edge/corner mouse drag snapping and `Super+Left/Right/Up/Down` tiling with translucent Cairo snap previews.
5. **System Monitor (`desktop_panel.cpp` & `task_manager_service.hpp`)**, **Live DiskMon (`disk_monitor.hpp`)**, and **Live NetMon (`net_monitor.hpp`)**: Taskbar resource graphs, `pkexec` `fanotify` filesystem monitor (`--diskmon-helper`), and `/proc/net/{tcp,tcp6,udp,udp6}` socket monitor with async reverse DNS.
6. **Folder Color Tags (`folder_color_service.hpp`)**: Per-folder color tinting stored in `folder_colors.ini`.
7. **Media Preview Player (`media_preview_service.hpp`)**: Embedded `mpv` / `vlc` IPC player with system tray mini-player, Picture-in-Picture window, and global media keybindings.
8. **FileManager1 D-Bus Service (`filemanager1_service.hpp`)**: Implements `org.freedesktop.FileManager1` (`ShowFolders`, `ShowItems`, `ShowItemProperties`) for browser *Show in Folder* integration.
9. **Network Browsing (`network_service.hpp`)**: `network:///` GVfs discovery and *Connect to Server* mount helper.
10. **`libunity` LauncherEntry (`unity_service.hpp` & `unity_shim.c`)**: Custom `libunity.so.9` shim + D-Bus listener rendering progress bars on taskbar buttons.
11. **Clipboard History (`clipboard_service.hpp`)**: Taskbar clipboard history popup and persistence.
12. **Equalizer & DSP (`eq_dsp_service.hpp`, `tpp_eq_ladspa.cpp`, `tpp_eq_shm.hpp`)**: Lock-free `/dev/shm/tpp_eq_<uid>.bin` shared-memory LADSPA plugin (`libtpp_eq.so`) running inside a dedicated 48 kHz PipeWire filter-chain instance with 10-band peaking EQ, `.vdc` biquad DDC, `.irs` FFT convolver, and STFT denoiser.
13. **Thunarx-3 Plugins Service (`service_thunarx`, `thunarx_host.hpp/.cpp`)**: Opt-in loader for native `libthunarx-3` `.so` extensions and the *Thunarx Plugins* settings tab.

## Latest Session Updates
- **Settings → General & i18n (`ThunarConfig`, `i18n.hpp`, `uca_and_plugins_ui.hpp`)**: Added `/misc-single-click-to-open` (default `false`) and `/misc-double-click-empty-go-up` (default `true`) with `tr(...)` keys in `i18n::default_keys()`, live-synced across `main.cpp` views (`IconView`, `CompactView`, `TreeView`) and `desktop_grid.hpp` (`Win7DesktopGrid`).
- **Details View (`main.cpp`, `app_state.hpp`, `xfce_integration.hpp`)**: Added `SortField::PERMS` and `SortField::OWNER`, persisted column widths (`/misc-col-w-*`), dedicated per-column `GtkCellRendererText` with cut-row dimming, fixed `GtkTreeView` rubber-band multi-selection and `bin_window` header coordinate conversion.
- **Multi-WM Session (`thunarcpp-xsession.in`) & Terminal (`xfce_integration.hpp`, `uca_and_plugins_ui.hpp`, `wm_switcher_service.hpp`)**: Added `XDG_RUNTIME_DIR` fallback, `GDK_BACKEND=x11`, D-Bus session socket detection before passing `--disable-server` to `xfce4-terminal`, `gio` autostart fallback, and safe `--working-directory=` argument replacement.

### v1.0.52 Updates
- **Cross-Distro Multi-WM & Terminal Fixes**: Forced `xfce4-terminal --disable-server` inside `TPP_XSESSION` / non-XFCE sessions (`xfce_integration.hpp`) and preserved Ubuntu/Snap `XDG_DATA_DIRS` + `NO_AT_BRIDGE=1` in `thunarcpp-xsession.in`.
- **i18n `=` Escaping & Deduplication**: Escaped `=` in `lang.ini` keys/values (`i18n.hpp`) and removed raw `=` from the single-click setting label (`uca_and_plugins_ui.hpp`) to prevent duplicate key upgrades on login.
- **Computer View (`computer:///`) Single-Click & Hover Sync**: Synced `build_win7_drive_view()` (`drive_view.cpp`) with `single_click_to_open` including pointer cursor and 220ms hover-to-select.
- **Session Startup Manager (`session_startup.hpp` & `desktop_props.hpp`)**: Added a 6th tab in Desktop Properties categorizing **Our Own Desktop** (`Thunar++` services + Polkit agent), **GNOME Services**, **KDE Services**, and **User Startup (`~/.config/autostart`)** with XDG `Hidden=true/false` persistence, live search/filtering, custom app creation, and a fixed non-overlay scrollbar.
- **Overlay Scrollbars & Full Service Persistence**: Added persistent `overlay_scrollbars` (`GTK_OVERLAY_SCROLLING`) and `service_window_snap` (`desktop.ini`) syncing across login/reload, locked `openbox_rc_path()` to isolated `~/.config/thunar-cpp/wm/openbox/rc.xml`, and synced `service_media_keys` to in-process File Manager windows.
- **LED Clock & Battery Enhancements (`desktop_panel.cpp`, `desktop_panel.hpp`):** Removed unused leading ghost segments on 12h single-digit hours (`1:23A`), rendered `'1'` using a slim two-segment layout, and added a **Hide percentage when full** option (`hide_battery_pct_when_full`) in the Battery popup.
- **Aero Peek Show Desktop Hover (`desktop_panel.cpp`, `desktop_props.hpp`, `x11_utils.hpp`):** Added Windows-style 440 ms `XQueryPointer` screen-corner hover peek on the Show Desktop edge strip (configurable in *Desktop Properties -> General Settings* and via right-clicking the strip).
- **Archive Creation, Password Encryption & Overwrite Safety (`context_menu.cpp`, `archive_vfs.cpp`):** Added compression levels (`Store`, `Fast`, `Normal`, `High`, `Ultra`), password protection with reveal toggle, AES-256 / ZipCrypto selection, `-mhe=on` header encryption for `.7z`/`.rar`, conflict prompts (`Cancel` / `Extract to New Folder` / `Overwrite`) on extraction, auto-selection of newly created archives, and **Send To -> Compressed (zipped) folder** (`sendto.hpp`).
- **Built-in SNTP Time Sync Fallback & Hint (`main.cpp`, `desktop_panel.cpp`):** Added `--sntp-sync` (UDP `pool.ntp.org:123`) fallback and an inline hint in *Date & Time Settings* when `systemd-timedated.service` or `systemd-timesyncd.service` is masked or stopped.
- **Resolution Sync, Statusbar Readability & Session Fixes (`main.cpp`, `win7_theme.hpp`, `wm_switcher_service.hpp`, `drive_view.cpp`):** Clamped floating file manager windows and reconfigured Openbox/IceWM/Fluxbox on RandR resolution changes, freed `Ctrl+Esc` from IceWM via `prefoverride` (`KeySysMenu=""`), added `--no-autostart` CLI flag (used automatically by `--reload` to skip `~/.config/autostart` entries), normalized `10pt` statusbar font across system themes, and synced the preview pane when opening drives via `Enter`.
- **Session Lifecycle & Login/Logout Hardening (`thunarcpp-xsession.in`, `session_dialogs.hpp`):** Flushed pending `DebouncedDiskFile` INI writes before logout/suspend/reboot/shutdown, tracked and terminated XDG autostart/Polkit background PIDs cleanly on logout, ordered cursor theme exports before D-Bus activation sync, and released lock-screen seat grabs when invoking external logout dialogs.
- **Context Menu Keyboard Mnemonics & Underlines (`main.cpp`, `desktop_panel.cpp`, `xfce_integration.hpp`):** Added conflict-free per-menu mnemonic assignment (`assign_menu_mnemonic()` / `make_panel_mnem_item()`) with Windows/Thunar preferred shortcut keys (`_Open`, `Cu_t`, `_Copy`, `_Paste`, `_Rename...`, `_Delete`, `P_roperties...`), literal underscore escaping, and Pango `<u>` markup rendering so shortcut underlines display immediately on mouse right-click across all GTK3 themes.

## Recent Maintenance Notes
- `main.cpp` / `context_menu.cpp`: Spotlight right-click actions removed; `pick_random_spotlight_wallpaper()` validates cached images with `gdk_pixbuf_get_file_info()` and deletes corrupt files; `add_menu_item()` uses `gtk_label_set_markup_with_mnemonic()`.
- `desktop_props.hpp` / `wm_switcher_service.hpp`: Desktop Properties uses `GDK_WINDOW_TYPE_HINT_NORMAL` (`keep_above = FALSE`); IceWM theme restarts pass `ICEWM_PRIVCFG` and strip `Theme=` from isolated `preferences`.
- `desktop_panel.cpp` / `desktop_grid.hpp`: Date & Time *Sync Now* steps `chronyc`/`systemd-timesyncd`/SNTP and refreshes UI clocks; `Win7DesktopGrid::navigate_arrow()` prioritizes same-row/col items and scrolls horizontally.
- `xfce_integration.hpp` / `context_menu.cpp`: Added `tpp_base64_encode()` / `tpp_base64_decode()`, recursive `Alt`-key mnemonic toggle across popup menus & submenus, clipboard-aware *Paste* sensitivity (`text/uri-list` + `x-special/gnome-copied-files`), and cleaned up desktop right-click submenu roots.
- `main.cpp` / `desktop_props.hpp`: Added **Windows Spotlight (Online)** source (`spot_` cache prefix, Base64-decoded API endpoint) and right-click context menu on wallpaper thumbnails (*Apply Wallpaper*, *Open Image*, *Show in File Manager*, *Copy Image Path*, and Spotlight-only *Remove Wallpaper*).
