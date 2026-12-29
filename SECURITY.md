# Security notes

Polaris runs inside the user's own Wayland session. It is not a privilege boundary:
it runs as the session user, and any process with the same uid can already connect to
the Wayland display, the session D-Bus and the user's files. The goal of this audit is
to make sure Polaris does not widen that trust surface through the things it *does*
control: IPC, config and `.desktop` parsing, D-Bus services, clipboard and
notifications, image decoding, temporary/cache files, spawning, and install/session
scripts.

Last audit: 2026-12-30 (Round 6 step 4). Tests: `make -j1 test`.

## Trust model

- **Same-user session is trusted.** Wayland clients, D-Bus clients and processes with
  the session uid are assumed to be the user's own programs. Polaris still validates
  their input and bounds allocations because buggy or malicious clients are common.
- **Other local users are untrusted.** The IPC socket, runtime directory, state/cache
  writes and temporary files must not let another user inject commands, read data or
  make Polaris overwrite arbitrary paths.
- **Files chosen through file pickers are untrusted data** (image decoders, config and
  `.desktop` parsers must not crash, hang or exhaust memory).
- **No privilege escalation.** Polaris never needs root, never calls `system()` or a
  shell with untrusted strings, and never sets setuid on installed files.

## Audit areas and fixes

### IPC (`src/compositor/ipc.c`, `src/common/ipc.c`)
- Socket lives in `$XDG_RUNTIME_DIR/polaris/` (fallback `/tmp/polaris-<uid>/`). The
  directory is created with `polaris_ensure_private_dir()`: it must be a real directory
  (never a symlink), owned by the session uid, mode `0700`, verified with `lstat` +
  `chmod`; if that fails, IPC is not exposed.
- Socket mode `0600`; connections are additionally checked with `SO_PEERCRED`
  (`cred.uid == getuid()`). Accepted IPC clients are capped at 128, and lines at
  `IPC_MAX_LINE` (longer lines get `err line too long` and the connection closes).
- Commands are tokenized without a shell; `open-path` rejects newlines and paths over
  4000 bytes; unknown commands return `err unknown command`.
- `--yes` is required for destructive IPC operations (power off/reboot/suspend);
  `POLARIS_TEST_POWER_BLOCK=1` blocks them in tests.
- The instance lock file is `0600` inside the private runtime directory; a second
  compositor cannot clobber the first one's socket or files.

### Screenshots and image caches (`src/common/util.c`, `src/compositor/ipc.c`,
`src/compositor/area.c`, `src/common/wallpaper.c`, `src/common/glass.c`)
- PNGs (`write_png_atomic`) are written to an unpredictable `mkstemp` file
  (mode `0600`) in the destination directory and atomically renamed over the target.
  Existing symlinks at the destination are replaced, never followed. Parent directories
  are not created implicitly, so a bad path fails instead of writing elsewhere.
- Default screenshot names include a timestamp and disambiguate collisions with
  `-1`..`-999` instead of silently overwriting an earlier screenshot.
- Glass cache metadata is `lstat`-checked as a regular file; `glass.raw` is opened
  with `O_NOFOLLOW`; both files are written atomically.
- Other state/config writers use `write_file_atomic_*` (`O_EXCL` temp file in the
  same directory, 16 retries, `0600`, `rename`, no symlink following at target).
- The built-in wallpaper cache reuses only a regular file (`lstat`), otherwise
  regenerates atomically.
- Image decoding (`src/common/wallpaper_pix.c`, `pwall_png_dimensions`): wallpapers and
  previews must be regular files no larger than 64 MB; source dimensions above 16384 px
  on either side are rejected *before* decoding. PNG headers are parsed directly (IHDR
  length/dimensions, no symlink following) so a crafted huge IHDR never reaches
  gdk-pixbuf or cairo; decoded surfaces are re-checked against the same limit.

### Config and `.desktop` parsing (`src/common/config.c`, `src/common/desktop.c`,
`src/common/util.c`)
- `read_file` is bounded (default 1 MB), refuses non-regular files and caps reads at
  `max_bytes`. Config keys are parsed with bounded integers/doubles and unknown keys
  are ignored; defaults always apply.
- `.desktop` files are read with a 64 KB cap and at most 4096 entries; fields are
  sanitized and the `Exec` line is split into argv directly without a shell. Disabled
  or malformed entries are skipped.
- Notifications and desktop notification text are bounded and sanitized before display
  or logging (no control/newline injection).

### Spawning (`src/compositor/server.c`, `src/compositor/osd.c`,
`src/compositor/menu.c`, `src/desktop/main.c`, `src/ui/ui.c`)
- All child processes use `fork` + `execvp` with an argv array; no `system()`,
  `popen()` or shell is used for application, terminal, portal or tool launching.
- Direct children are reaped via `SIGCHLD` handling; UI capture helpers
  (`pui_run_capture`) set `PR_SET_PDEATHSIG=SIGKILL` and check `getppid()` to avoid
  orphaned helper processes if the panel/settings process dies.
- The file manager (`polaris-desktop`) opens paths only after rejecting newlines,
  uses `lstat` for copy/rename/delete decisions, creates freedesktop trash `.trashinfo`
  files with `O_EXCL`, and verifies source paths before recursive removal. It never
  deletes outside the chosen trash/target paths.

### Clipboard and notifications (`src/compositor/services.c`,
`src/compositor/notify.c`, `src/compositor/notifydbus.c`, `src/clip/main.c`)
- Clipboard history is capped at 8 entries in the compositor (64 in the history
  window) and each entry at 4096 bytes; notifications are capped at
  `POLARIS_NOTIF_MAX`. The clipboard selection source properly frees wlroots MIME
  arrays on destruction.

### D-Bus and session services (`src/compositor/services.c`,
`src/compositor/notifydbus.c`, `src/compositor/osd.c`, `src/compositor/systemtheme.c`)
- Services operate only on the session bus; no system bus calls, no policy changes,
  no background daemons. Missing bus/services are treated as absent features.
- Power actions require explicit confirmation (`--yes`); the OSD volume/brightness
  paths only call standard user tools (`wpctl`, `pactl`, `brightnessctl`,
  `light`) and never write kernel tunables directly.
- XDG portal D-Bus activation is limited to the session bus and uses fixed argv.

### Session script and install (`contrib/polaris-session`, `Makefile`)
- `polaris-session` resolves its own directory safely, requires `XDG_RUNTIME_DIR` to
  exist, be owned by the current uid and (warn) mode 700, sets session environment
  variables, and `exec`s the compositor directly. No temporary files or elevation.
- `make install` copies binaries, desktop entries and the session script into
  user-selected `PREFIX`/`SESSIONDIR`/`BINDIR` paths; no setuid bits, no
  post-install scripts. Install as the user or as root only for system paths chosen by
  the administrator.

## Tests added

- `tests/test_util.c`: `polaris_ensure_private_dir` creates/tightens to 0700, rejects
  symlinks without touching the target, rejects regular files; `write_png_atomic`
  writes a 0600 PNG with no temp leftovers, replaces a destination symlink without
  modifying the linked file, and fails cleanly for missing directories / invalid
  surfaces.
- `tests/test_wallpaper.c`: PNG IHDR checks accept a sane header, reject huge
  dimensions (65536 px), zero dimensions, non-PNG/short files, missing paths and
  symlinked PNGs.

## Residual risks and UNVERIFIED items

- Wayland clients and session D-Bus peers are trusted by design; a malicious same-user
  process can still use the normal Wayland/D-Bus APIs (same as any compositor).
- gdk-pixbuf/cairo/fontconfig decoders are external libraries; Polaris bounds inputs
  (size, dimensions) but cannot guarantee third-party decoders are bug-free.
- Headless software GLES2 verification only; real DRM/GPU, hardware cursor,
  multi-output and live session behaviour are **UNVERIFIED** here.
- Real session-owned orphan processes noticed during testing were left untouched;
  no live Mango session or user config was modified during the audit.
