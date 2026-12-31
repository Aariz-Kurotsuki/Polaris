# HANDOFF — polaris-lock: reference layout, animations, 0.5 s stats, focus blur

Last updated: 2026-12-31. Repo: `/home/artix/Projects/atlas-wm`, branch `main`.
Latest checkpoint: Round 7 (see below). Earlier code commit: `db561cc` (feat(lock): reference layout, light animations, 0.5 s stats,
scroll-to-open focus blur). Earlier lock commits: `4ab080b`, `6565746`.

## What the lock screen is now

One native client, `build/polaris-lock` (PAM auth in a worker thread, no password ever
written to disk). Compositor keeps the `ext-session-lock-v1` server, locked-state IPC
and input boundary, and the abandoned-lock backdrop.

Layout (follows the Starlit reference for placement only; the reference artwork is
not copied or bundled — the active wallpaper/theme is used):

- Top-left: brand star + "Polaris".
- Top-centre: big clock (130 px weight 300), date, fixed tagline
  `LOCK_TAGLINE` = "Beyond the desktop" with thin side rules.
- Low-centre: the seal at `V*0.73` with hint + `^` chevron under it.
- Left column: `SYSTEM` card (CPU with 60x18 mini sparkline, Memory, Disk, Net
  `↓ rx` / `↑ tx`) upper-middle; quote card (user `lock_quote` or built-in, with
  decorative quote mark and "— Polaris") bottom-left.
- Right column: `SESSION` card (user@host, Uptime, Power, "Polaris Shell · PAM")
  bottom-right, with the power button in its corner.
- Power menu opens above the power button; confirm dialog stays centred.
- `--print-layout W H` prints `scale side seal prompt power menu-item-0..3
  confirm-cancel confirm-ok monitor session quote-card clock hint` — use it in tests
  instead of hardcoded coordinates.

Interaction:

- Seal phase: click the seal, **scroll anywhere** (vertical pointer axis — mouse
  wheel or two-finger swipe, either direction), press Enter, or just start typing to
  open the password prompt.
- Prompt open (REVEAL/INPUT, no popup): the rest of the screen is **blurred and
  dimmed** and only the prompt card + hint/error + chevron stay sharp
  (`prompt_focused()` in `draw.c`). The seal animation and its partial frames pause
  then. The 0.5 s stats tick does not paint the sharp SYSTEM card in focus mode.
- `Enter` submits (also during the reveal animation if text was typed), `Esc`
  clears text or closes the prompt when empty, `Ctrl+U` clears, `BackSpace` edits.
- Power menu items require confirmation (`Enter`/`Esc` cancel; only clicking the
  confirm button acts). Confirmed power actions are the only mutating IPC while locked.

Animations and timers:

- `STATS_INTERVAL 0.5` s. Ambient seal motion (orbit rings, drifting markers,
  constellation sway/twinkle, star breath) is paced to whole output vblanks at a 30 fps
  target (2 vblanks at 60 Hz, 4 at 120 Hz; `ambient_period_for_hz`), runs only while
  sealed with no popup, advances its deadline by whole periods and skips missed ones,
  and resyncs from `wl_surface.frame` callbacks so timer drift cannot push frames
  across refreshes. A frame whose buffer is still busy is dropped rather than replayed
  late. The lock wallpaper uses the shared `pwall_draw_fit()` with the config's
  `wallpaper_fit` (same framing as the desktop).
- Prompt slide/fade and hint/chevron glide during reveal; power menu slides + fades
  (0.18 s); confirm scrim fades and dialog scales/slides/fades (0.20 s), 30 fps only
  during transitions. All driven by the existing poll timeout, no extra threads.
- Idle CPU is kept low by caching a logical-size "still" per output and repainting
  only small regions: the seal motion rect on ambient ticks, the SYSTEM card rect on
  stats ticks (both in one commit when they coincide), via cairo clip +
  `damage_buffer` on compositor v4+; buffer-busy defers and re-renders on release.
  The main loop renders whenever `dirty`, `stats_due`, `ambient_due` or `prompt_due` is
  set. Full still rebuild happens on non-focus dirty frames (input, popups, resize,
  clock minute); the still surface is reused across rebuilds.
- Focus mode is cached for the whole focus session: while the prompt is open
  (`REVEAL`/`INPUT`/`CHECKING`, no popup) the blurred + dimmed scene is built once into
  the per-output surface (`lock_draw_focus_base`, keyed only by output size; the blur
  source is the already-downscaled `bg->blur`, which cut base build to ~19 ms) and
  kept until focus ends or the output resizes. Reveal, typing, checking, errors and
  hover use partial prompt-region repaints (`prompt_due`+`lock_prompt_region`,
  ~3.7-4.2 ms for the full prompt frame at 2428x1365, pixel-identical to the full
  static render); only a full focus frame blits the whole base. Clock/date, stats and
  hover updates are skipped while focused and picked up by the full redraw on leaving
  focus. `still_valid` stays false during focus.

Security/input boundary (verified in `scripts/test-lock.sh`):
- Compositor `lock_engage()` ends pointer/keyboard/touch seat grabs, stops all
  keyboard repeat timers and clears focus; grab-begin listeners cancel any grab a
  client requests while locked. Synthetic repeats are only forwarded to the lock
  surface. `lock_unlock_session()` stops repeats again.
- Locked IPC allow-list: `version`, `status`, `blur-status`, `frame-times`,
  `confirm-status`, bare `keyboard-layout`, `launcher-anchor`, bare `night-light`;
  clipboard/notifications/windows/pinned/rect/mesh/subscribe are denied. Confirmed
  `power <action> --yes` is accepted only when the IPC peer PID equals the locker's
  PID captured from the `ext-session-lock-v1` client credentials.
- Lock surfaces guard against the scene tree being destroyed by its surface (tree
  destroy listener nulls `ls->tree`) so detach never double-destroys; the unused
  `lock_input_focus_lost()` helper was removed.

## Key files

| File | Role |
| --- | --- |
| `src/lock/lockcore.h/.c` | Design-unit layout (`lock_layout_compute`), card constants, hit tests, formatting helpers. Shared with unit tests (no cairo). |
| `src/lock/draw.h/.c` | `lock_view`, `lock_draw_static` (full still layer incl. focus blur), `lock_draw_seal_motion` (animated seal only), `lock_seal_ambient_rect`, `lock_draw_stats` / `lock_stats_region`, `lock_draw_screen`, `lock_prompt_focused`, `lock_draw_focus_base` / `lock_draw_focus_prompt` (cached focus mode). **Keep this file ASCII**: special glyphs are C `\x` escapes. |
| `src/lock/main.c` | Wayland client, input (pointer incl. axis scroll, keyboard, virtual keyboard), timers, still-layer cache and partial rendering, PAM worker handoff, `--print-layout`. |
| `src/lock/stats.c` | CPU/memory/disk/network sampling, `LOCK_STATS_HIST 48` (24 s CPU history at 0.5 s). |
| `tests/test_lock.c` | Config, layout (+ popup/power/hint geometry, scales, 1280x720, 1280x1600), hit tests, formats, PAM (temp conf dirs), wipe. |
| `scripts/test-lock.sh` | End-to-end: disabled gating, native phase (idle sample, scroll reveal + focus frame + Esc, seal click, wrong/correct password, power menu, Enter cancel, typing unlock), locktest server phase, fallbacks. Coordinates come from `--print-layout 1280 720`. |
| `scripts/vptr.c` | Test virtual pointer injector: `move`, `click X Y [btn]`, `drag X1 Y1 X2 Y2`, **`scroll X Y STEPS`** (axis). |
| `docs/user-guide.md`, `docs/architecture.md`, `README.md`, `PROGRESS.md` | Updated for layout, animations, 0.5 s stats, focus blur and scroll. Latest details in the last PROGRESS checkpoint. |

## Verification (all run in this workspace, headless, isolated temp dirs)

- `make -j1` — clean (`-Wall -Wextra -Werror`; always build single-job).
- `make -j1 test` — ALL TESTS PASSED.
- `bash scripts/test-lock.sh` — all 87 checks passed (idle sample 0–1 CPU ticks / 3 s,
  ~44 MB RSS). Derives click coordinates from `--print-layout`.
- `bash scripts/test-launcher-position.sh` and
  `bash scripts/test-quicksettings-clipboard.sh` — passed before the focus-blur
  change; the last change only touches `src/lock/*`, `scripts/vptr.c`,
  `scripts/test-lock.sh` and docs.
- Manual headless harness (`/tmp/opencode/lock-manual/manual6.sh`, config
  `lock_enabled = on`, `glass = off`, 1280x720, pixman): idle while locked
  `cpu_ticks_5s=1, rss≈44 MB`; scroll reveals; focus-mode idle 1 tick / 4 s; wrong
  password shows red "Incorrect password. Try again." under the prompt; correct
  password unlocks; relock → scroll reveals → Esc hides (still locked) → seal click
  reveals. Screenshots reviewed: `shots/f2-focus.png` (blurred backdrop, crisp
  prompt) and `shots/f3-error.png`.

### How to re-run quickly

```sh
cd /home/artix/Projects/atlas-wm
make -j1 && make -j1 test
bash scripts/test-lock.sh            # ~1-2 min, uses temp HOME/rt, never touches the live session
HOME=/tmp/empty XDG_CONFIG_HOME=/tmp/empty/cfg build/polaris-lock --print-layout 1280 720
```

If a headless test leaves a process behind, kill by PID (`ps -eo pid,args | grep
'build/polaris'`), never `pkill -f` and never touch the live `/usr/local/bin/polaris`
session (PID 1283028 at the time of writing; PID 1438364 when the handoff was
continued).

## Not verified / next steps

- **Follow-up fix (2026-12-31, live feedback "micro freezes" + buggy left card +
  wallpaper scaling):** (1) `sample_net()` read `rx_bytes` into both counters, so the
  card always showed identical download/upload rates; it now reads `tx_bytes` for the
  upload counter. (2) `lock_stats_init()` took two CPU samples back-to-back, so the card
  opened at a bogus 100% and the sparkline kept that spike; init now primes the counters
  once and shows the average since boot until the first 0.5 s delta (net rates start at
  0 B/s). (3) the lock backdrop's own cover matrix had inverted translation signs,
  shifting the wallpaper down-right and leaving uncovered strips at the top/left; it now
  calls the shared `pwall_draw_fit()` with `wallpaper_fit` like the desktop. (4) ambient
  pacing lowered from 30 to 24 fps (below the software compositor's ~27 fps ceiling) and
  a missed ambient frame is dropped instead of double-committed on buffer release, which
  removes the periodic micro-stutter. Verified: `make -j1`, `make -j1 test`,
  `scripts/test-lock.sh` 87 checks green (idle 6 ticks/3 s); headless 2428x1365 renders
  confirm wallpaper coverage, partial stats frame pixel-identical to full redraw.
  Installed `build/polaris-lock` to `/usr/local/bin/polaris-lock`; real-session check
  still pending with the user.
- **Frame-rate fix (2026-12-31, after the first continuation):** the live lock screen
  felt low-fps for three reasons, all fixed: (1) the main loop only called
  `render_output` for `dirty`, so stats and ambient ticks never painted unless a
  buffer release happened to arrive (seal animation effectively frozen, stats not
  updating); the loop now also renders on `stats_due`/`ambient_due`. (2) ambient seal
  motion raised from 10 to 30 fps. (3) focus frames rebuilt the blur + dim + copy every
  frame (66-77 ms CPU at the live 2428x1365 logical size, ~13-15 fps); the blurred,
  dimmed base is now built once per focus session and reused, prompt drawn on top
  (~11 ms/frame, pixel-identical to the old renderer). Stats and ambient ticks that
  coincide draw in one commit. The prompt now stays focused through `CHECKING` too, so
  PAM verification and the error message no longer flash the sharp scene. Verified:
  `make -j1`, `make -j1 test`, `scripts/test-lock.sh` green (87 checks; idle 7-10 CPU
  ticks / 3 s at 1280x720, ~44 MB RSS; threshold raised to 15 ticks; one power-menu
  timing flake in one of four runs). Installed `build/polaris-lock` (sha256
  `6afb79c2…`, 647896 bytes) to `/usr/local/bin/polaris-lock`, same backup as before.
  Still to check by the user: real-session smoothness and CPU after the next lock.
- **Real session (UNVERIFIED):** checking appearance, blur quality and animation
  smoothness on the real outputs, wallpaper, theme, `ui_scale` and real PAM `login`;
  live idle CPU/RSS with the user's wallpaper; real touchpad two-finger scroll and
  mouse wheel behaviour (only a virtual pointer axis event was tested); multi-output
  focus blur.
- **Continued 2026-12-31 (host workspace):** `git push` succeeded — `db561cc`, the
  handoff commit and the docs follow-up are on `origin/main`. `make -j1`,
  `make -j1 test` and `bash scripts/test-lock.sh` re-run green. Only
  `/usr/local/bin/polaris-lock` was stale (605672 bytes, built 01:27); the other
  installed binaries already matched `build/`. It was replaced with the tested
  `build/polaris-lock` (sha256 `515c81e7…`, 642480 bytes; previous binary kept at
  `/usr/local/bin/polaris-lock.bak-pre-db561cc`). The compositor resolves
  `polaris-lock` on `PATH` at lock time, so the new lock screen takes effect on the
  next lock without restarting the session. Live Polaris session (PID 1438364 at
  that time) was not restarted, locked or disturbed; no packages were installed.
  Still to do by the user: lock once to see the new screen on the real outputs and
  unlock with the real password.
- Possible follow-ups if asked: touch swipe-up gesture on the seal (currently scroll,
  click or typing), per-monitor wallpapers, music/weather cards from the reference
  (intentionally not implemented), easing curve tuning after seeing it on real 60 Hz
  hardware.

## Taskbar opacity fix (2026-12-31)

`bar_background = opaque` used to force `opacity = 1.0` in
`pshell_style_resolve()` (`src/common/shellstyle.c`), so the taskbar **Opacity**
slider and `bar_opacity` did nothing whenever Background was Opaque — including the
bar, launcher, panel, menus, notifications, OSD, confirm card and lock cards. The
resolver now always uses `bar_opacity` (clamped 0..1) for the fill and scales the base
tint by it; `opaque` only disables the backdrop blur (100 = fully solid, lower values =
flat see-through tint), while `translucent` keeps the 0.55 opacity / 0.42 tint caps.
`tests/test_shellstyle` updated accordingly; Settings description and
`docs/user-guide.md`, `docs/keybinds.md`, `docs/architecture.md` document the new
meaning. Verified headless: with `opaque` the classic bar strip's pixels differ between
`bar_opacity = 20` and `80`. Installed `polaris`, `polaris-bar`, `polaris-launcher`,
`polaris-panel`, `polaris-lock`, `polaris-settings` (backups
`/usr/local/bin/*.bak-pre-shellstyle`); the compositor respawned the live bar on the new
binary (no session restart).

## Freecode resize / border cursor fix (2026-12-31)

Freecode asks for server-side decorations, so Polaris draws its 24 px title bar and
`wm_toplevel_edges_at()` treated the whole title-bar height as "in title", disabling
the top resize band (and the top corners' vertical resize) for every window with a
Polaris title bar — dragging the top border moved the window and no resize cursor
appeared. Also, `server_cursor_update()` returned early whenever the focused client
had set a cursor surface, so the compositor's resize cursor never showed over client
surfaces at the left/right/bottom borders (Chromium/Electron always sets one).

Changes: `wm_toplevel_edges_at()` keeps the outer top `POLARIS_BORDER_GRAB` band
resizable inside the title bar except over the window-button zone; `server.h` /
`input.c` remember the client cursor surface + hotspot and add `cursor_edge_override`
so a resize band wins over the client cursor and the client's cursor is restored after
the pointer leaves. Freecode's own 800x600 minimum still caps shrinking (outer 800x624).

Verified headless (`/tmp/opencode/edge-test.sh`, synthetic SSD client with min size
800x600 and client cursor): top-edge drag down 40 -> 1100x700 to 1100x660 with y +40;
title-bar drag moves only; bottom-edge drag up 20 -> 660 to 640; bottom-edge shrink
clamps at 624; top-left corner drag moves x/y and shrinks width. `make -j1` clean,
`make -j1 test` ALL TESTS PASSED. Cursor image itself was not observable headless.
Installed `/usr/local/bin/polaris` (backup `polaris.bak-pre-resize-cursor`); the live
compositor keeps running the old binary until the next session, so these fixes apply
after logout/login (the live bar already has the taskbar opacity fix).

## Automatic CSD for header-bar apps (2026-12-31)

Lyra (atlas-edit) and Orion (atlas-monitor) are GTK3 apps using GtkHeaderBar; GTK3 never
binds xdg-decoration, so Polaris gave them SSD and a second title bar. A WAYLAND_DEBUG
trace showed Orion reserves 20 px CSD shadow margins (surface buffer larger than the
declared xdg window geometry: `set_window_geometry(20,20,1268,672)`), drawing its own
header. Fix: `xdg_surface_has_csd_margins()` in `src/compositor/xdg.c` detects
surface > window-geometry; `toplevel_auto_csd()` in `wm.c` applies it to clients
without a decoration object on each commit; `deco_mode_for()` uses it when a
decoration object exists but the client never set a mode, and still honours explicit
SERVER_SIDE (Electron/Freecode, Qt) and CLIENT_SIDE requests. `deco_push_mode()`
re-evaluates on commits and only calls `set_mode` when the mode actually changes
(previously the commit listener was removed after the first send, so late CSD margins
were missed). New `polaris_toplevel.has_deco` marks clients whose mode is owned by the
decoration handler.

Verified headless (`/tmp/opencode/csd-test.sh`, `/tmp/opencode/margin-test.sh`):
Orion floated clamps 820x520 (no 24 px title offset, screenshot shows a single Orion
header); Lyra 900x600 single header; plain edgeclient keeps SSD (800x600 -> 800x624);
synthetic margin client outer min: explicit SERVER_SIDE 800x624, CLIENT_SIDE 800x600,
mode-unset 800x600, no-decoration 800x600. `make -j1 test` ALL TESTS PASSED. Live
session compositor still runs the old binary; takes effect next session.


## Round 7 — media, SNI tray, lock layout/security, idle and lag fix (2026-12-31)

**Lag report ("polaris animation in the lock screen is laggy").** Live laptop had
`BAT0 capacity=0`, `status=Not charging`, `ADP0 online=1`. The old low-battery pause
condition checked only `has_battery && !charging && pct <= 15`, so it paused the seal
while plugged in. Fixed: `lock_stats_low_battery()` in `src/lock/stats.c` requires
`has_battery && !charging && !ac && battery_pct <= 15`; `sample_power()` honours the
existing `POLARIS_SYSFS` override so tests/benchmarks can use a fake battery, and
`tests/test_lock.c` adds `test_low_battery()` (NULL, no battery, discharging, AC,
charging, 16%). Headless cadence: active fake 80% battery = 97 commits / 2.972 s
(median 31.27 ms, p95 32.49 ms); fake 10% discharging = 6 stats-only commits / 3 s.
The rebuilt `build/polaris-lock` has the fix; `/usr/local/bin/polaris-lock` and the live
session were NOT restarted/installed by this work.

**Features added on top of the previous lock screen:**
- MPRIS media bridge in the compositor (`src/compositor/media.c`) over the session
  D-Bus event loop (no polling; optional reconnect timer), best-player selection
  (Playing > Paused, Stopped hidden but still a Play target), bounded metadata,
  `http(s)/file`-only art URLs, and `$XDG_CACHE_HOME/polaris/media.state` snapshot for
  the locker. IPC `media status|prev|play|play-pause|next`; state JSON/subscribe
  `media {...}` line. Bar media pill, Quick Settings media card
  (`src/panel/main.c`), lock media card (`src/lock/*`), and locked-session transport
  restricted to the locker PID. `POLARIS_TEST_MEDIA=1` enables the bus in headless.
- StatusNotifierItem tray (`src/compositor/tray.c`): built-in
  `org.kde.StatusNotifierWatcher` + host, SNI property/menu handling, bounded JSON
  (`tray list`), IPC `tray activate|context <service>` / `tray menu <service> [item-id]`,
  per-bar-instance state on a second session-bus connection. Bar draws SNI chips and an
  overflow chip. (dbusmenu dropdown rendering and IconThemePath/pixmap icons were
  added later as item 3 — see PROGRESS.md and docs/architecture.md.) No session-bus
  retry storm.
- Lock layout store (`src/common/locklayout.c`) with validated JSON at
  `~/.config/polaris/lock-layout.json`, atomic mode-0600 write, symlink refusal, corrupt
  fallback, and Settings **Lock Screen** layout editor (drag/resize on snap grid,
  visibility, colours, opacity/radius/font scale, media/caps/stats switches,
  Save/Undo/Reset). Locker loads it at startup and adds media card, Caps Lock and
  keyboard-layout indicators, and low-battery animation pause (AC-aware).
- Idle auto-lock + delayed screen-off: `idle_timer_cb` requests the lock when
  `lock_enabled = on`, then switches outputs off 15 s after the session locks; activity
  wakes outputs and resets the timer. `suspend_timeout` is added in the follow-up
  Settings change (see PROGRESS).
- Lock-before-suspend: `services_run_power("suspend")` starts the locker, waits in
  250 ms steps up to 4 s, and only then runs `systemctl suspend`; cancels with a log
  error if the lock does not engage. `POLARIS_TEST_POWER_BLOCK=1` still bypasses
  `systemctl` headless before this path.
- Locked IPC allow-list narrowed to harmless probes plus locker-PID `power ... --yes`
  and `media prev|play|play-pause|next`; `tray`, `media status`, window/clipboard/
  notification lists, subscribe, mesh and mutations are denied. Cooldown on failed PAM
  remains a UI gate (0.5/1/2/4 s). `contrib/polaris-lock.pam` is an optional sample
  service file (install command in SECURITY.md/user-guide; never installed by build/tests).
- Tests: `tests/test_locklayout.c`, `tests/test_mediameta.c`; `make -j1 test` runs 14
  test binaries. Docs updated: SECURITY.md (new session-lock/privacy section), this file,
  PROGRESS.md, docs/user-guide.md, docs/keybinds.md, docs/architecture.md,
  docs/benchmarks.md (Round 7).

**Verification:** `make -j1` clean, `make -j1 test` ALL TESTS PASSED; headless isolated
E2E (`/tmp/opencode/e2e/e2e.sh`, `e2e_idle.sh`) — see PROGRESS for final counts;
benchmarks in `docs/benchmarks.md` Round 7 (lock engage 260.7 ms median, prompt reveal
223.2 ms, unlock 193.4 ms; idle unlocked 0.00% CPU / 46 MB PSS; locked active 4.14% total;
frame draw 0.59 ms ambient at 720p; media updates only on change). Screenshots under
`/tmp/opencode/e2e/shots/`.

**Follow-up (Settings lock/suspend times):** `suspend_timeout` added to common
config (default 0, 0..86400, parsed/formatted, `test_config` checks); compositor
`services.c` gained an independent `auto_suspend_timer` off `idle_last_ms`
(armed/disarmed by `server_apply_idle_config` and reset by `server_activity`, removed
in `services_fini`); expiry logs `idle: N seconds without input, suspending`, restarts
the idle window and calls `services_run_power("suspend")` (secure lock-first path).
Settings **Power & Session** rows are now **Lock after** (`idle_timeout`, description
notes it needs Lock screen), **Suspend after** (`suspend_timeout`), **Lid action**,
**Lock screen**. Headless isolated verification: `/tmp/opencode/e2e/e2e_suspend.sh`
8/8 (timer fire, live disable via `set-config`, activity reset, full timeout after
input) and `e2e_suspend_lock.sh` 5/5 (auto-suspend locks first then fake
`systemctl suspend`); workspace left clean with no stray test processes.

**Do not touch:** live Polaris compositor PID 1438364 (bar 1851190, desktop 1438592,
settings 2022581) and never lock the real session in tests.

## Gotchas

- `draw.c` must stay ASCII (write special glyphs as C hex escapes; edit via a Python
  patch script written with the file tool, not inline JS template literals with
  backticks/escapes).
- `tests/test_lock` links only `lockcore.o`/`auth.o` (no cairo), so draw helpers
  cannot be unit-tested there; layout math is tested via `lock_layout_compute`.
- Partial-frame paths: stats-only requires `l.side && show_monitor && !prompt_focused`;
  ambient-only requires the seal rect; both fall back to a full still rebuild if the
  buffer is busy or the still is missing, and a failed still allocation falls back to
  `lock_draw_screen`.
- `lock_surface_listener` needs its forward declaration before `output_attach_lock`
  (it is defined after the configure handler).
- Config lives at `$XDG_CONFIG_HOME/polaris/config` (not `$XDG_CONFIG_HOME/config`).
- `--print-layout` output is logical surface pixels for the given `W H` and the
  configured `ui_scale`.
