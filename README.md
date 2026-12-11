markdown
## Unreleased

### Added
- FIFO transfer queue rows in File Operations with per-job **Cancel** buttons.
- Shared **Cancel All** button shown only when waiting jobs exist, switching **Cancel** to **Cancel Current**.
- `BackSpace` (Back/Forward), `Alt+Left`/`Right`/`Up`, and per-tab folder selection memory.
- Optional **Delete Permanently** context-menu toggle in Settings (`/misc-show-delete-in-context-menu`, off by default).

### Fixed
- Scoped transfer cancellation by `job_id` and kept paused transfers paused when new jobs queue up.
- Fixed async recursive search tab lifetime (`tabs_by_id`), cache invalidation on mutations, and `has_mtime` handling.
- Moved multi-item Properties folder sizing off the GTK thread and fixed its poll-timer teardown.
- Warned on duplicate targets in Bulk Rename instead of aborting silently.
- Stopped `ThunarConfig::save()` from overwriting `thunar.xml` and quoted
