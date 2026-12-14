## Thunar++ `v1.06`

### ✨ New Features
* **Desktop Volume Management (`-d` / `--desktop`):**
  * Double-click unmounted drives on the Desktop to mount and open them automatically.
  * Right-click unmounted drives for **Mount Volume** / **Mount and Open**, or right-click mounted drives for **Unmount Volume** / **Eject Volume**.
  * Automatically refreshes Desktop icons when volumes are mounted or unmounted externally.
* **Custom Action Editor (`uca.xml`):**
  * Added **Edit Selected...** and double-click row editing in **Settings -> Custom Actions** while preserving existing `unique-id` and selection `<range>` attributes.
* **XFCE4 Integration Checkboxes:**
  * Replaced multi-button toggles with live state-synced checkboxes in **Settings -> XFCE4 Integration**:
    * **Install Application Menu Launcher (`.desktop`):** Installs/removes `~/.local/share/applications/thunar-cpp.desktop` and `~/.local/share/xfce4/helpers/thunar-cpp.desktop` so **Thunar++** appears in XFCE Preferred Applications.
    * **Use Thunar++ as Default XFCE4 File Manager:** Syncs `helpers.rc`, `xdg-mime`, and `gio mime` (unchecking restores official Thunar).
    * **Use Thunar++ as Default XFCE4 Desktop:** Replaces `xfdesktop` with `thunar-cpp -d` at XFCE4 login and switches the active session immediately (unchecking restores `xfdesktop`).

### ⚡ Performance Improvements
* **`dir_fd`-Relative `statx()` Scanning:** Opens directories once with `O_DIRECTORY` and issues relative `statx()` calls per entry, eliminating redundant VFS path walks on large directories.
* **Lazy Viewport Thumbnail Decoding:** Decodes visible thumbnails on scroll (`value-changed`) and view-mode switches instead of scanning from the top of large image folders.
* **Non-Blocking Desktop Wallpaper Browser:** Incrementally scans `/usr/share/backgrounds` and `/usr/share/xfce4/backdrops` via `g_idle_add` so **Desktop Properties** opens instantaneously.
* **Upgraded `Makefile`:** Parallel `-flto=auto`, exact `-MMD -MP` per-file header dependency tracking, `make debug` (`-fsanitize=address,undefined`), and `make install` / `make uninstall`.

### 🐛 Bug Fixes & Hardening
* Fixed right-click context menus for virtual Desktop items (`Computer`, `Trash`, and volumes) which were previously shadowed by the `trash:///` check.
* Guarded `fs::file_size()` on non-regular files (FIFOs, sockets, device nodes) in **Properties** to prevent displaying `-1ULL` (`16.0 EB`).
* Prevented potential use-after-free when closing the window while a background recursive search is finishing.
* Enabled immediate cancellation during large recursive directory scans in `FileTransferManager`.
* Treated single-dot dotfiles (e.g., `.bashrc`) as extensionless during Bulk Rename.
