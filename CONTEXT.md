# Thunar++ (`thunar-cpp` v1.0.34) — Project Context & Architecture

**Thunar++** is a fast, lightweight C++17 / GTK3 / GIO file manager and desktop icon/wallpaper manager built as a modern replacement and companion for XFCE4 Thunar and `xfdesktop`. It preserves full compatibility with native `thunarx-3` `.so` extensions, `~/.config/Thunar/uca.xml` custom actions, and GTK3 bookmarks while adding Opera/Chromium-style titlebar-mixed tabs, dual-pane split view, a lazy-loaded directory tree side pane, a Windows 7 Drive & NTFS Partition view, in-place archive browsing, LRU directory caching, viewport-lazy thumbnail decoding, POSIX sequential I/O transfers, a Windows 7-style interactive desktop icon grid, and instant type-ahead navigation.

---

## Build & Install (CMake)

Requires Linux >= 4.11 and glibc >= 2.28 for `statx`. Verified against Ubuntu 22.04 / 24.04 / 26.04 LTS packages (`cmake`, `build-essential`, `pkg-config`, `zlib1g-dev`, `libgtk-3-dev`, `libglib2.0-dev`, `libthunarx-3-dev`; `gvfs` enables `trash:///` and volume mounts outside Xfce).

    cmake -B build && cmake --build build -j && ./build/thunarcpp

* **`CMakeLists.txt` Build Types & Optimizations:**
  * `RelWithDebInfo` (default when `CMAKE_BUILD_TYPE` is unset): Builds with `-O1 -g0` and strips unneeded symbols for fast incremental testing.
  * `MinSizeRel`: `-DCMAKE_BUILD_TYPE=MinSizeRel` builds with `-Os -flto=auto` whole-program size + link-time optimization and strips unneeded symbols (used for `.deb`, `.rpm`, and Arch Linux packages).
  * Precompiled Headers & Parallel Translation Units: Uses `target_precompile_headers` (`CMAKE_PCH_INSTANTIATE_TEMPLATES ON`) across 8 `.cpp` units (`main.cpp`, `desktop_panel.cpp`, `context_menu.cpp`, `properties.cpp`, `archive_vfs.cpp`, `drive_view.cpp`, `file_transfer.cpp`, `thunarx_host.cpp`).
  * `Release`: `-DCMAKE_BUILD_TYPE=Release` compiles all `*.cpp` with `-std=c++17 -O2 -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-unwind-tables` (plus auto-detected `ccache` and `mold`/`lld` linkers), links `thunarcpp` with `-Wl,--gc-sections,--as-needed,-O1`, and strips unneeded symbols.
  * `Debug`: `-DCMAKE_BUILD_TYPE=Debug` builds an unstripped `-O1 -g -fsanitize=address,undefined` binary for runtime memory and UB testing.
  * `install`: `sudo cmake --install build` installs `$(BINDIR)/thunar-cpp`, symlink `$(BINDIR)/thunarcpp`, and `$(DATADIR)/applications/thunar-cpp.desktop`.
  * `CPack` & Multi-Distro CI: Configured `CPACK_PACKAGING_INSTALL_PREFIX "/usr"`, CPack `DEB` (`postinst`/`prerm` Openbox autostart hooks), CPack `RPM` (with system directory ownership exclusions), and GitHub Actions containers building native packages for **Ubuntu 22.04**, **Ubuntu 24.04**, **Ubuntu 26.04**, **Debian 12 (Bookworm)**, **openSUSE Tumbleweed**, and **Arch Linux**.

---

## Recent Features & Hardening (`v1.0.34`)

* **One-Click Panel Power Actions, Battery Percentage Toggle & KDE Logout Backdrop (`desktop_panel.cpp`, `session_dialogs.hpp`):** Replaced confirmation dialogs in the Battery/Power popup with direct one-click **Lock Screen**, **Log Out**, **Sleep**, **Restart**, and **Shut Down** actions; moved **Show Battery Percentage** from Panel Preferences into the Battery popup; and added a KDE-style dimmed desktop backdrop plus active TTY/console session warning (`<utmpx.h>`) to the Start Menu Leave Session dialog.
* **Cross-Distro Session/Terminal Hardening, Service Safety & Parallel Translation Units (`CMakeLists.txt`, `xfce_integration.hpp`, `desktop_panel.cpp`, `archive_vfs.*`, `drive_view.*`, `file_transfer.*`):** Exported `XDG_CURRENT_DESKTOP`/`XDG_SESSION_DESKTOP` + D-Bus activation environment in `thunarcpp-xsession`; added cross-distro terminal support (`konsole`, `qterminal`, `kitty`, `alacritty`, `wezterm`, `tilix`, `terminator`) with proper `--hold`/title/pin matching; added zero-RAM CLI archive streaming (`spawn_argv_to_fd`); hardened Start Menu/Clipboard weak pointers and Aero snap state resets; and enabled CMake PCH + separate `archive_vfs.cpp`, `drive_view.cpp`, and `file_transfer.cpp` units.
* **Zero-Dependency Runtime `libthunarx-3` (`thunarx_host.hpp/.cpp`), Configurable Task Manager Service (`task_manager_service.hpp`), and Live-Inspector WM Theme Gallery (`wm_theme_gallery.hpp`):** Replaced compile-time `libthunarx-3` linkage with `GModule` runtime symbol resolution, added Task Manager Service selection in **Desktop Properties -> Services**, added `udevadm` reload/trigger hooks in `CMakeLists.txt`, disabled Fluxbox `workspacewarping`, fixed Power Mode dropdown focus-out & Panel Preferences layering, and cleared the X11 root window to black on logout.
* **Start Menu Shortcut Editor, `.desktop` Action Priority & Cross-Distro Terminal/Session Polish (`desktop_panel.cpp`, `xfce_integration.hpp`, `task_manager_service.hpp`, `CMakeLists.txt`):** Added **Edit Shortcut...**, **+ Add Custom App...** (with Category & **Run in Terminal** toggle), and **Reset Override / Delete Custom App** in the Start Menu; prioritized `[Desktop Action ...]` entries on taskbar Window List and Pinned Quick Launch context menus with fallback; added cross-distro terminal auto-detection (`build_terminal_exec_cmd`); and hardened `thunarcpp-xsession` multiarch `openbox-autostart` lookup and sequential WM handoff.

### Earlier in `v1.0.31`

* **Modular `Services` Tab in Desktop Properties (`desktop_props.hpp`, `unity_service.hpp`, `unity_shim.c`, `window_snap_service.hpp`, `folder_color_service.hpp`, `clipboard_service.hpp`, `media_preview_service.hpp`, `filemanager1_service.hpp`):** Standardized all 6 opt-in, disabled-by-default background services under dedicated `*_service.hpp` headers:
  1. **libunity LauncherEntry Service (`unity_service.hpp`, `unity_shim.c`):** Pre-compiled `libunity.so.9` (`UnityInspector` + `LauncherEntry`) shared-library shim + `com.canonical.Unity.LauncherEntry` D-Bus listener for browser download progress bars, paired with per-dialog X11 XID taskbar progress bars exclusively on **File Operations** and **Extracting from Archive** windows (with dead XID pruning).
  2. **Aero Window Snapping (`window_snap_service.hpp`):** Multi-monitor mouse drag-to-edge half/quarter/maximize tiling (adaptive `120ms` idle / `25ms` active X11 polling + dead XID pruning) + optional `Super + Arrow` snapping, `rc.xml.thunarcpp` backup/restore, and **Restore Default Openbox Config**.
  3. **Folder Color Tags (`folder_color_service.hpp`):** Right-click folder tinting (`Blue`, `Green`, `Orange`, `Purple`, `Red`) persisted in `folder_colors.ini` across file manager and desktop grid.
  4. **Clipboard History (`clipboard_service.hpp`):** RAM-only 20-item clipboard snippet history panel button/menu.
  5. **Media Preview Player Service (`media_preview_service.hpp`):** Toggleable inline audio/video preview player with selectable **`mpv`** (`--wid` + JSON IPC) or **`vlc`** (`cvlc --drawable-xid` + `--rc-unix`) backend and single-active-player enforcement across windows.
  6. **Browser "Show in Folder" (`filemanager1_service.hpp`):**
  7. **Window Manager Switcher (`wm_switcher_service.hpp`):** Live switching between Openbox, IceWM, and Fluxbox with automatic config backup/restore, `XCURSOR_THEME` synchronization, dynamic **Restore Default** config reset for the active WM, conflict suppression (hiding IceWM/Fluxbox panels, edge-snap thresholds, and duplicate Super keybinds), and clean `thunarcpp-xsession` logout teardown. Opt-in `org.freedesktop.FileManager1` D-Bus service + `~/.local/share/dbus-1/services/org.freedesktop.FileManager1.service` activation file so browser downloads (`ShowItems` / `ShowFolders`) open in `Thunar++` and highlight the target file.
* **Windows-Style `Super+R` Run Dialog, Cut Ghosting & Desktop/Theme Hardening (`desktop_panel.cpp`, `main.cpp`, `desktop_grid.hpp`, `win7_theme.hpp`, `xfce_integration.hpp`, `recursive_search.hpp`, `archive_vfs.hpp`):**
  * Added `Super+R` Run dialog (20-item `run_history.txt`, `$PATH` + `.desktop` autocomplete, folder/URL/terminal/root routing, `Browse...` picker, and Start Menu **Run...** shortcut).
  * Added 45% opacity ghosting for cut (`Ctrl+X`) items across Icon, Details, Compact, and Desktop Grid views until pasted, overwritten, or cancelled via `Escape`.
  * Added single-instance `htop` / Task Manager toggle + right-click menu on the panel CPU & RAM monitor.
  * Added `:disabled` CSS styling in Windows 7 Light/Dark themes (dimming Auto Sleep controls while Presentation Mode is active), depth-balanced `<keybind>` stripping in `openbox/rc.xml`, recycled X11 `Window` XID `WM_CLASS` cache pruning, cached X11 `_TPP_LAUNCH_URI` atoms, archive overwrite pre-validation, and deduplicated `has_program_in_path()` + `DevInoKey` helpers.
  * Moved **Clock Format (12-Hour / 24-Hour)** and **Show date on panel clock** into **Date & Time Settings** with live preview and Lock Screen clock synchronization; added cross-distro **Power Mode** (**Power Saver**, **Balanced**, **Game Mode / Performance**) via D-Bus `PowerProfiles` + kernel sysfs/udev (`90-thunarcpp-power.rules`), modeless WM theme galleries (`wm_theme_gallery.hpp`), RAM-only scroll persistence in Desktop Properties, per-window atomic thumbnail decoding, and `dpkg-dev`/`binutils` + Arch `PKGBUILD` CI fixes.

---

## Module Architecture

* **`app_state.hpp`, `main.cpp`, `context_menu.cpp`, `win7_theme.hpp`, `x11_utils.hpp`:** Shared model (`COL_*`), CSD titlebar tabs, single-process desktop + in-process file manager windows, `Places` + lazy `Directory Tree` side pane, resizable `GtkPaned` Preview Pane, cut-item ghosting, and token-substituted Windows 7 Aero themes.
* **`desktop_grid.hpp`, `desktop_panel.hpp/.cpp`, `desktop_props.hpp`, `session_dialogs.hpp`:** Windows 7 / 11 desktop panel, `Super+R` Run dialog, 32-bit ARGB System Tray, single-instance `htop` monitor, `nmcli` Wi-Fi/DNS manager, Battery/Brightness/Night Light/Power menu, desktop icon grid, and 5-tab Desktop Properties.
* **`unity_service.hpp`, `unity_shim.c`, `window_snap_service.hpp`, `folder_color_service.hpp`, `clipboard_service.hpp`, `media_preview_service.hpp`, `filemanager1_service.hpp`:** The 7 modular, opt-in background services configured in Desktop Properties -> **Services** (including `wm_switcher_service.hpp` for live Openbox/IceWM/Fluxbox switching and `thunarcpp-xsession`).
* **`drive_view.hpp/.cpp`, `archive_vfs.hpp/.cpp`, `archive_ui.hpp`, `deb_installer.hpp`, `properties.cpp`, `thunarx_host.*`, `file_transfer.hpp/.cpp`, `bulk_rename.hpp`, `recursive_search.hpp`, `uca_and_plugins_ui.hpp`, `sendto.hpp`, `bookmarks_and_openwith.hpp`, `metadata.hpp`, `xfce_integration.hpp`:** Drive analyzer, virtual archive VFS, built-in `.deb` installer, POSIX Properties & checksums, `thunarx-3` plugin host, 128 KB Copy/Move engine, Bulk Rename, async recursive search, `uca.xml`/`sendto.conf` editors, bookmarks, and XFCE4 integration.
