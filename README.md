# Thunar++ (v1.0.1)

Fast C++17 / GTK3 / GIO desktop file manager for XFCE4.

## Build
    make
    ./thunar_cpp

## Highlights
- Tabbed browsing, optional split view (`F4`), and Icon / Details / Compact views
- FIFO transfer queue with pause/resume, per-job **Cancel**, and shared **Cancel All**
- `BackSpace`, `Alt+Left`/`Right`/`Up`, type-ahead jump, and per-tab folder selection memory
- `Shift+Delete` permanent delete (optional context-menu item in Settings, off by default)
- XFCE integration, GTK3 bookmarks, `uca.xml` custom actions, Send To, bulk rename, and `thunarx-3` plugins

## Changelog

### 1.0.1 (2026-12-11)
- FIFO transfer queue rows with per-job **Cancel**, shared **Cancel All**, and **Cancel** -> **Cancel Current** switching
- Scoped transfer cancellation by `job_id` and preserved paused state when new jobs queue up
- Async recursive search tab lifetime (`tabs_by_id`), cache invalidation on mutations, and `has_mtime` handling
- Async multi-item Properties folder sizing and clean poll-timer teardown
- Duplicate-target warning in Bulk Rename
- Stopped `ThunarConfig::save()` from overwriting `thunar.xml` and quoted `xfconf-query` property arguments
