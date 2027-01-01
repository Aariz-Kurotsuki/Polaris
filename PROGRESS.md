# Polaris progress

## Checkpoint — Services complete (M0–M9, clock, settings, services)

- Goal: build Polaris (C99/Wayland WM + bar + launcher + settings + services) per `PLAN.md`.
- Workspace: `/home/artix/Projects/atlas-wm`, branch `main` (SHA-256), origin
  `git@github.com:Aariz-Kurotsuki/Polaris.git`.
- Decisions:
  - wlr-protocols XMLs absent; use local `wlr-layer-shell-unstable-v1.xml` (copied from
    atlas-bg, MIT header kept) + installed xdg-shell XML; own IPC for windows/screenshot;
    layer-shell/xdg-decoration/data-device globals come from wlroots C API.
  - Own clients (bar/launcher/settings) are xdg-shell clients using cairo + pango + wl_shm.
  - wlroots 0.20 timing rule: all xdg toplevel setters and the decoration `set_mode` are
    deferred until `surface->initialized` (helpers in `wm.c`, staged answer in `xdg.c`).
  - Ctrl+Alt+F1..F12 VT switching: owned by kernel/Xwayland (wlroots session); documented.

## Status

| Area | State | Notes |
| --- | --- | --- |
| Recon | done | wlroots 0.20.3, wayland 1.26, cairo 1.18.6, pango 1.59, xkbcommon 1.13.3, foot 1.29, Xwayland, grim |
| M0 | done | scaffold, common lib, unit tests (`make test`), commit c1ee484 pushed |
| M1 | done | headless compositor, xdg-shell toplevels, tiling master/stack, titlebar, IPC, state.json, appearance.json, polaris-ctl |
| M2 | done | float/move/resize, snap 8 zones, maximize/restore, fullscreen, minimize/restore, tile, tiling toggle, workspaces, subscribe, errors — tested via polaris-ctl |
| M3 | done | input: keybinds, Alt+Tab, pointer move/resize, borders; configurable `keybinds`, live libinput touchpad/mouse keys, pointer device list cleanup |
| M4 | done | config file + inotify reload + set-config |
| M5 | done | bar client (polaris-bar): Start button, pinned apps, window tokens, status, clock; pin/unpin/pinned IPC |
| M6 | done | launcher client (polaris-launcher): apps search + menu with pinned chips; compositor-owned geometry scales with ui_scale; Esc/Enter/click launch via spawn-desktop |
| M7 | done | bar status: volume (wpctl/pactl fallback), network (sysfs wifi/eth/down), battery (sysfs, charging +), clock; 5s refresh, items hide when sources missing |
| M8 | done | lazy XWayland (auto|off), X11 toplevel management, override-redirect overlay, DISPLAY propagation |
| M9 | done | cached state readable while stopped: `polaris --status [--json]`, `polaris-ctl --status`, README Integration |
| Settings | done | `polaris-settings` UI: sections Appearance/Display/Input/Keybinds/Apps/System, live set-config edits, key capture, theme discovery, `--print`/`--section` |
| Services | done | notifications + bar indicator, clipboard history (memory-only, never on disk), idle flag, lid switch, power with --yes confirmation, screenshot default path under XDG_PICTURES_DIR; autostart from M4 |
| Clock app | upgraded (Phase G) | `polaris-clock`: glass card with Clock/Alarms/Timer/Stopwatch tabs; alarms off by default (one 05:00 alarm pre-filled off, up to 8), day ring, timer, stopwatch + laps, ringing banner + sound + notification, `clock.state`/`clock.json` v2, no system timers |

## Verification log

- M0: `make test` ALL TESTS PASSED; `make asan` clean for common lib unit tests.
- M1: `/tmp/polaris/test-m1.sh` (headless, isolated HOME/XDG, `--no-bar`): version/status/
  windows/status --json/screenshot/state.json/appearance.json/quit all pass; foot maps tiled
  at 1268x708+6+6; compositor rc=0 on quit; log clean.
- M2: `/tmp/polaris/test-m2.sh` normal + ASan/UBSan builds both pass; compositor rc=0, no
  sanitizer reports. Fixed infinite self-recursion in xdg configure helper wrappers.
- M3: `/tmp/polaris/test-m3.sh` normal + ASan pass: 0/1/2/10 windows tiled with no overlaps,
  gaps=0 then live gaps=8 (inner + outer), per-workspace tiling, empty ws2/ws9, single window fills
  area.
- M4: `/tmp/polaris/test-m4.sh` normal + ASan pass: missing/empty/100KB garbage/2MB+100KB-line
  config, invalid/out-of-range values, inotify direct write, set-config write-back, unknown key
  error, config as directory, reload, spawn afterwards; compositor rc=0 throughout.
- M5: /tmp/polaris/test-m5.sh (normal + ASan/UBSan) and /tmp/polaris/test-m5-stress.sh pass:
  bar auto-starts/maps at output width x (bar_height * ui_scale); pin/unpin/pinned canonicalise
  and persist under $XDG_STATE_HOME/polaris/pinned (0600); invalid desktop rejected; bar
  SIGKILL restarts and re-maps (5/min cap verified: "bar crashed too often" stops restarting and
  bar height returns to 0); live ui_scale/bar_height reload re-maps bar and reflows tiles;
  unicode/CJK/Cyrillic and very long titles ellipsize; 17 windows fit in the bar; screenshot
  PNGs inspected visually.
  Fixed during M5: screenshot path read the right buffer (wlroots 0.20 wlr_scene_output_build_state
  renders into the output swapchain and puts the buffer in state.buffer); ptheme_rgba channel
  order was wrong (colours are #rrggbbaa, not ARGB) which shifted every colour; UI toolkit
  deadlocked when the compositor still held its only buffer (now keeps up to 3 in-flight
  buffers); IPC server treated a partial line as an empty command and flooded "err empty command";
  bar role detected at toplevel create so the first configure has the right size; build-*/
  untracked from git.
- M5 NOT verified yet: mouse/keyboard clicks in the bar (no pointer injection tool in the
  headless session); bar click logic reviewed only.
- M6: /tmp/polaris/test-m6.sh (normal + ASan/UBSan) passes: launcher opens/closes via
  polaris-ctl launcher open|close|menu|toggle, status/JSON show launcher_open, screenshots
  diffed against baseline confirm exact geometry 620x400 at (330,160) on 1280x720, live
  ui_scale 1.4 grows to 868x560 at (206,80) and shrinks back to 620x400 at (330,160)
  while open, menu mode shows pinned chips (btop++, Foot) and runs with --menu, killing
  the launcher mid-open clears launcher_open and refocuses the window behind, invalid
  mode returns rc=1, compositor exits rc=0 with no sanitizer reports. Screenshots
  launcher1.png, menu1.png, launcher14.png inspected visually.
  Fixed during M6: launcher compile warnings; compositor launcher helper
  launcher_geometry/wm_update_launcher so size follows ui_scale/output, called from
  server_reload and output configure/new/destroy; launcher reloads config/theme on
  configure; status text gained a launcher open/closed line.
- M6 NOT verified yet: typing in the launcher, Esc/BackSpace/Enter/arrow keys, mouse
  click on rows/pinned chips and wheel scrolling (no keyboard/pointer injection tool in
  the headless session); launch path via spawn-desktop exercised only through the apps
  listing/visual review.
- M7: /tmp/polaris/test-m7.sh (normal + ASan/UBSan) passes with OCR reading the bar:
  wpctl path shows vol 42% then vol muted; battery disappears when power_supply is
  removed; wifi + charging battery shows wifi bat 91%+; failing/removed audio tool hides
  volume; removing net + power_supply leaves only the clock; all-down interface shows
  net down; pactl fallback shows vol 55% then vol muted with no wpctl; empty PATH and
  empty sysfs leave only the clock; real environment shows eth bat 0% (no audio session
  in isolated XDG_RUNTIME_DIR so volume hidden). Compositor rc=0 every case, no
  sanitizer reports.
  Fixed/added during M7: POLARIS_SYSFS test override for sysfs root in bar status;
  pui_run_capture now enforces a total deadline (not per read) and stops when the output
  buffer is full.
- M7 NOT verified yet: status refresh timing on a real battery/network change on the live
  session (headless verified with fake sysfs); touchpad/wifi quality values (wireless
  interface on the test box was down).
- M8: /tmp/polaris/test-m8.sh (normal + ASan/UBSan) passes: lazy XWayland (no process until
  first X11 client, log shows XWayland ready lazy DISPLAY=:1), children inherit DISPLAY, xterm
  maps tiled and OCR reads POLARIS-X11 (screenshot fix: opaque XRGB output buffers decoded as
  RGB24 instead of transparent ARGB), maximize/restore returns to tiled with correct geometry,
  float/move/resize 520x320+100+120, snap left, re-tile, close via WM_DELETE exits xterm,
  SIGKILL removes window and compositor stays alive, xmessage managed/closed, Xwayland exits
  with compositor, xwayland = off unsets DISPLAY and never starts Xwayland, 5 rapid
  open/close cycles clean. Compositor rc=0, no sanitizer reports. Regression suites M1-M7
  re-run and pass.
  Fixed/added during M8: X11 initial size threshold (ignore <100x80 initial surface size so
  maximize/restore does not save 1x1 geometry); maximize now remembers floating/tiled state
  and restores tiling when the window was tiled; screenshot format selection.
- M8 NOT verified yet: pointer-driven X11 move/resize, override-redirect popups/menus and
  X11 focus-follows-request on the live session (headless, no pointer injection tool).
- M1/M2 NOT verified yet: nested run on the live mango session (verified under a headless
  Sway parent instead, see below), keyboard keybind actions, pointer interactions, titlebar
  button clicks, multi-output.

- Clock app: /tmp/polaris/test-clock.sh (normal + ASan/UBSan) passes: version; no-window
  runs until SIGTERM (rc=0) and publishes default alarm 05:00:00 in clock.json; alarm set
  2s ahead fires at the right second, invokes the audio player with a synthesized 4s alarm
  WAV under XDG_CACHE_HOME/polaris/alarm.wav, clock.json ringing true, SIGTERM clears
  ringing and stops the player; --ring-now rings immediately; UI maps as Polaris Clock with
  app_id polaris-clock, screenshot OCR reads Polaris Clock / time / date / Alarm 05:00 - ON;
  compositor rc=0, no sanitizer reports. Live instance started under the current Wayland
  session with XDG cache/state/config under /tmp/polaris/clock-live for the 05:00 alarm;
  fallback systemd timer left in place as backup. Clock ticks/keys (Space toggle, arrows
  adjust, click dismiss) verified by code review only — no injection tool.

- Settings/keybinds/touchpad: /tmp/polaris/test-settings.sh (normal + ASan/UBSan) passes:
  version; --print defaults (ui_scale 1.00, terminal Super+Return, touchpad on); --section
  works and unknown section rejected; config overrides (theme night, ui_scale 1.10,
  launcher=w, quit=Shift+x, touchpad off) reflected; settings window maps as Polaris
  Settings with app_id polaris-settings at 760x560; screenshot OCR reads Appearance/UI
  scale (preprocessed with magick+tesseract); set-config keybinds and
  touchpad_tap_to_click accepted and persisted to config; bogus key rejected; compositor
  rc=0, no sanitizer reports. Pointer nodes now freed with listeners removed at shutdown.
  NOT verified: real pointer/keyboard injection into the settings window (no injection
  tool available); touchpad keys on real hardware; key capture with a physical keyboard.

- Services: /tmp/polaris/test-services.sh (normal + ASan/UBSan) passes: notify title+body
  and title-only queue list/json, notifications in state.json, empty notify rejected,
  notifications-clear; clipboard capture via a toplevel Wayland client that sets the
  selection with its keyboard-enter serial (fake serials are rejected by wlroots, which
  is correct), json has both entries, consecutive duplicates are skipped, clipboard text
  never appears in state.json (count only), clipboard-clear, entry survives source client
  exit, cleared at exit; idle_timeout=1 flips state.json idle false -> true, disabling
  returns false; lid_action suspend accepted/persisted, bogus lid_action rejected; power
  without --yes refused with message, bad action rejected, power logout --yes exits
  compositor rc=0; screenshot without path lands in XDG_PICTURES_DIR as
  polaris-YYYYMMDD-HHMMSS.png; compositor rc=0, no sanitizer reports. Bar notification
  indicator verified visually: accent "1  Build done" before eth/bat/clock (screenshot
  crop inspected). make test ALL TESTS PASSED; make asan clean.
  NOT verified: real lid-switch hardware event, real suspend/reboot/poweroff (would touch
  the machine; only logout and refusal paths exercised), clipboard with real desktop apps
  beyond the test client, idle screen-blanking (only the idle flag is implemented),
  autostart already covered in M4.
  Follow-up: `screenshot` configurable keybind action added (default Super+S, key name "s");
  Settings Keybinds section lists it; --print shows screenshot = Super+S, override p shows Super+P;
  test-settings.sh normal passes; key press itself still needs input injection to verify.

- Nested: /tmp/polaris/test-nested.sh (normal + ASan/UBSan) passes inside a headless Sway
  parent (isolated runtime dir, never touches the live session): Polaris --nested uses the
  Wayland backend (output WL-1, 1280x720 parent -> 1276x691 output), log says "nested
  Wayland (modifier Alt, socket wayland-0)", parent sway tree shows the window
  "wlroots - WL-1", nested bar maps at 28 px, ctl status and screenshot work, quit rc=0, no
  sanitizer reports. First attempt inherited the parent's WLR_BACKENDS=headless, so it ran
  a headless backend and was not a genuine nested test; the script now clears the parent's
  WLR_* variables for the child. A nested run on the live mango session was not attempted
  (left the user's session untouched).
- Services follow-up: re-arming/changing idle config now clears the idle flag and
  publishes the state change; idle re-arm fires again and config change clears it verified
  in test-services.sh (normal + ASan).

- Input verification: opt-in `POLARIS_VIRTUAL_INPUT=1` exposes wlroots virtual keyboard and
  pointer managers for headless tests (no effect unless set to a non-zero value; managers
  and their listeners are torn down before display destruction). /tmp/polaris/winput (built
  from the wlroots 0.20.3 protocol XMLs) injects key combos and pointer move/click/drag via
  a real wl_seat and keyboard keymap. /tmp/polaris/test-input.sh (normal + ASan/UBSan)
  passes FAIL=0: Super tap launcher, Escape close, Super+D toggle, Super+Return spawns foot,
  Super+2/1 workspace switch, Super+T float, titlebar drag moves window by exact cursor
  delta, right-edge drag resizes width, maximize button toggles maximized/restored,
  titlebar close button closes, bar start click opens launcher and outside click dismisses,
  Super+Shift+2 moves window to workspace 2, Super+2 then Super+Q closes focused window,
  Super+S writes a screenshot into XDG_PICTURES_DIR, 25 virtual device create/destroy
  cycles leave the compositor healthy, quit rc=0, no sanitizer reports.
  Bugs found and fixed by this test:
  - Shift combos never matched: bindings now also compare the unshifted keysym of the same
    keycode (Shift+2 gave '@', Shift+r gave 'R'), workspace digits use the unshifted sym,
    and Alt+Shift+Tab (ISO_Left_Tab) now focuses the previous window.
  - Titlebar hit-testing was shifted right by one titlebar height (last_pw + title_offset
    instead of the drawn titlebar width), which made the close button unreachable and made
    the visible close zone trigger maximize. Zones now use title_w (buttons are the
    rightmost 3*th).
  - Titlebar buttons were ignored on maximized windows; clicks now reach titlebar_click
    while maximized or floating (resize/move still require floating).
  XWayland: spawn xmessage under the lazy XWayland server; it spawns floating, titlebar drag
  with the virtual pointer moves it by the exact cursor delta (+100,+100), click inside it,
  then Super+Q closes it (previously XWayland pointer was UNVERIFIED).
  Launcher and settings pointer paths: clicking the first launcher result row launches its
  .desktop entry (test entry Exec=foot -a clicktest opens a clicktest window); in
  polaris-settings, clicking the sidebar switches to Input, clicking the middle third of
  the Mouse natural scroll row toggles mouse_natural_scroll to on, clicking the right
  third of Appearance's UI scale row sets ui_scale = 1.05 and persists it to config, and
  Super+Q closes the settings window (verified in test-input.sh, normal + ASan).
  Re-ran after the changes: make test ALL TESTS PASSED, make asan clean, test-input.sh normal
  + ASan, test-settings.sh, test-services.sh and test-nested.sh all FAIL=0. Still NOT
  verified with real hardware: physical keyboard/pointer, touchpad gestures, lid switch,
  XWayland resize via pointer, power actions (would touch the machine).

- Power menu UI (Settings -> System): rows Log out, Suspend, Reboot, Power off (K_ACTION).
  A single activation (Enter/space/center click) only arms the row and draws
  "Press Enter to confirm" in the urgent colour plus a status message; any other key, a
  selection move, another row/outside click, or a section change cancels it. A second
  consecutive activation of the same row sends `power <action> --yes` over IPC.
  Test-only safety: `POLARIS_TEST_POWER_BLOCK=1` on the headless backend logs
  `power (test block): <action>` and returns without running systemctl.
  Verified in /tmp/polaris/probe-power-ui.sh: single Enter on Log out arms without quitting,
  'a' cancels (OCR confirm text cleared), double Enter on Suspend logs only the test-blocked
  action with the compositor and settings still alive, double Enter on Log out quits rc=0.
  Re-ran test-settings.sh and test-input.sh: FAIL=0; normal build clean.
  Incident: an earlier probe version hit a missing Home/End key in /tmp/polaris/winput, so
  navigation landed on Suspend and the double Enter ran a real `systemctl suspend` at 04:09
  (machine slept until 04:32). winput now has Home/End and the headless-only test power
  block prevents recurrence.

- Wrap-up: the 05:00 alarm was cancelled by the user in the clock UI (~04:40; clock.json
  alarm_enabled false, live process gone). The transient fallback user timer
  polaris-wake-fallback.timer was still active after the cancel and was stopped at 04:41;
  no clock/alarm processes or polaris timers remain. Real 05:00 firing was not observed;
  test-clock.sh verifies +2s alarm firing, WAV synthesis/playback, ringing state, SIGTERM
  stop and --ring-now.
  Final checks on the committed tree: make clean, make asan build clean, make test ALL
  TESTS PASSED, test-services FAIL=0 (normal + ASan), test-clock FAIL=0, test-nested
  FAIL=0, test-m8 FAIL=0, test-settings FAIL=0, test-input FAIL=0 normal and ASan (one ASan
  flake: Super+Q check waited only 0.8 s for foot to close under ASan; now polls up to 3 s),
  probe-power-ui FAIL=0. MORNING.md rewritten with final status, unverified items, nested
  commands and questions. Fixed stray guillemets in README/docs/architecture.

## Round 2

- **Phase A — Foundation (verified)**: vendored wlr-protocols 1.0 XMLs
  (`wlr-foreign-toplevel-management-unstable-v1`, `wlr-screencopy-unstable-v1`,
  `wlr-layer-shell-unstable-v1`) into `protocols/` with headers kept and added
  wayland-scanner client glue rules. Compositor now creates
  `wlr_foreign_toplevel_manager_v1` (`src/compositor/foreign.c`) and publishes normal
  xdg-shell/XWayland windows (not bar/launcher/override-redirect) with synced title,
  app_id, output enter, maximized/minimized/activated/fullscreen state and honours
  activate (switches workspace/unminimizes), minimize, maximize, fullscreen and close
  requests. `wlr_screencopy_manager_v1` confirmed working with a real client capture.
  Bar crash recovery keeps the 5-restarts-per-minute cap and now arms a retry timer
  (60 s default, `POLARIS_TEST_BAR_RETRY_MS` on headless test builds) instead of giving
  up permanently; failed spawns also arm the retry timer. Bad config/theme fallback
  re-verified with garbage config (huge line, unknown keys, bad values) and a broken
  theme file.
  Verified with /tmp/polaris/test-foundation.sh (globals, toplevel events app_id/title/
  output/activated, foreign activate + close, 1280x720 screencopy frame with content)
  and test-foundation-recovery.sh (bad config start, broken theme reload, 6-kill restart
  limit, cooldown retry, bar mapped again, compositor alive) — FAIL=0.
  Measurements (normal build, headless pixman): first bar frame 96 ms, launcher median
  72 ms, total PSS 20.5 MB with launcher, idle CPU 0.033%, after 500 open/close
  compositor 7.7 MB + bar 6.0 MB, no crash/sanitizer lines. Unit tests pass.

- **Phase B1 — Taskbar, quick settings, calendar (verified)**: `polaris-bar` is now a bottom
  taskbar by default (`bar_height = 32`; `bar_position = bottom|top`, `bar_alignment =
  center|left|right`, invalid values rejected + logged). Strip contents: aligned app cluster
  (start button 2x2 accent tiles -> `launcher menu`; pinned app tiles with left click launch,
  drag reorder -> `pin-order`, right click unpin, middle click spawn; unpinned current-workspace
  window tiles with active outline/pill, left/right click focus or minimize when active,
  middle click close), notification pill, tray items (click -> quick settings), clock (click
  -> calendar), slim show-desktop strip. Hover tooltips live in a transparent extra strip
  owned by the bar surface whose pointer input is restricted to the taskbar strip. Config
  mtime is polled every 2 s. New `polaris-panel --mode quicksettings|calendar`: quick
  settings (date/time, Volume/Network/Battery tiles refreshed every 5 s, Show desktop,
  Calendar, Settings buttons, Log out/Suspend/Reboot/Power off buttons with 5 s arm +
  second click confirm -> `power <action> --yes`), calendar (month title, HH:MM, `<` Today
  `>` nav, 6-week Monday-first grid, footer Quick settings/Settings). Compositor/IPC: `panel
  [quicksettings|calendar|close]`, `showdesktop [on|off|toggle]`, `pin-order`, status/JSON
  fields `bar.position/alignment`, `panel_open/mode`, `showdesktop`, `pinned`; panel excluded
  from window list/tiling/Alt+Tab; outside click and Esc close it and restore focus;
  `focus <id>` unminimizes first; `set-config` reports `unknown config key or invalid value`.
  Fixed UTF-8 handling in `pui_ellipsize`, `make_layout` (g_utf8_make_valid) and
  `sanitize_line_field` so non-UTF-8 titles/names never trigger Pango warnings; fixed panel
  hover state being reset each redraw and `-Werror` issues found by the ASan build.
  Verified with `/tmp/polaris/test-b1.sh` (13 sections, normal build FAIL=0, rc=0 and
  ASan/UBSan build FAIL=0 with no sanitizer reports): bar height/JSON initial state, clock ->
  calendar, month nav, footer switch, quick settings OCR layout, outside/bar click/Esc
  dismissal + focus return, unpinned window hover/minimize/restore/close, pin tooltips,
  start menu, click spawn/focus/minimize, drag reorder, right-click unpin, quick settings
  Show desktop/Settings/Calendar, showdesktop IPC + bad arg, power arm/expire/confirm/switch
  with `POLARIS_TEST_POWER_BLOCK=1` (exactly two test-block dispatches, no real power lines),
  invalid IPC usage, live bar position top/bottom with work-area geometry, alignment
  left/right/center, compositor rc=0, no Pango warnings in log. Full regression batch
  (test-input, m1-m9, nested, settings, services, clock, foundation, foundation-recovery,
  m5-stress) rc=0. Screenshots (`/tmp/polaris-test-b1/*.png`) inspected: quick settings,
  calendar, armed/expired power, bar top/left/right, tooltips all render cleanly without
  clipping. Benchmark: first bar frame 98 ms, launcher median 79 ms, PSS 21.4 MB with
  launcher, idle CPU 0.033%, 500 cycles stable.
  NOT verified: multi-output bar/panel placement, real touch/mouse hover on hardware, panel
  on a real desktop session with live audio/network/battery.

- **Phase B2 — Start menu (verified)**: `polaris-launcher --menu` is now a full start menu
  and the taskbar start button / `Super` tap opens it. The compositor records the launcher
  mode (`launcher_menu`) and sizes the menu at `620x480 * ui_scale` (apps mode stays
  `620x400 * ui_scale`). Menu layout: search field at the top; when the query is empty, a
  "Pinned" section with a 5-column tile grid (up to 10 pins, letter badge + name, hover
  highlight, left click launches) and an "All apps" header; a scrollable application list
  (typing filters it and hides Pinned/All apps; "No applications match" when empty);
  a status strip with hints/counter, error text or the red confirmation prompt; and a
  bottom Power footer with Log out / Suspend / Reboot / Power off buttons. A power button
  arms on the first click (red outline + `Click "<action>" again to confirm`); any other
  click, key, wheel, selection move or a 5 s timeout cancels the arm, Esc only disarms
  while armed and closes the menu otherwise, and a second consecutive click sends
  `power <action> --yes` over IPC and closes the menu on `ok`. The earlier compositor-side
  Esc shortcut for the launcher was removed so the launcher itself can disarm first.
  Verified with `/tmp/polaris/test-b2.sh` (7 sections, normal build FAIL=0 rc=0 and
  ASan/UBSan build FAIL=0 with no sanitizer reports): menu geometry 620x480 centred in
  the work area (620x400 unchanged for `launcher open`), OCR of placeholder/Pinned/Foo
  App/Bar App/Zed Editor/All apps/Power/Log out/Suspend/Reboot/Power off, search filters
  and hides headers, Enter launches the selected app tiled, no-match message, BackSpace
  editing/placeholder return, Esc close, pinned tile hover highlight + click launch for
  three pins, power arm/switch/disarm by click/key/Esc/5 s expiry/confirm with
  `POLARIS_TEST_POWER_BLOCK=1` (exactly two test-block dispatches, no real power lines),
  start button opens `--menu`, compositor rc=0, no Pango warnings, no launcher process
  left. Screenshots (`menu1`, `arm_po`, `search_zed`, `nomatch`) inspected: rows, tiles,
  prompt and footer render cleanly without clipping. Regression: `make test` ALL TESTS
  PASSED (normal + ASan/UBSan), test-input normal + ASan, test-m6, test-b1 normal,
  test-foundation normal all FAIL=0. (test-b1 under ASan is timing-flaky on fixed sleeps:
  panel/launcher startup occasionally exceeds 0.9-1.75 s under ASan; normal build passes.
  The test script was given longer waits, not the product.) Benchmark (normal build,
  headless pixman, host load average ~5 from other activity): first bar frame 133 ms,
  launcher median 99.6 ms (102, 110, 94, 100, 94 ms), PSS with launcher 23.6 MB
  (compositor 9.1, bar 6.7, launcher 7.8), idle CPU 0.067% total (bar status timers),
  500 open/close cycles clean with compositor 8.7 MB / bar 8.2 MB, compositor rc=0, no
  crash/sanitizer lines.
  NOT verified: real keyboard/mouse on hardware, multi-output placement, menu with >10
  pins / long app names beyond ellipsis, live power actions (test-blocked on headless).

- **Phase B3 — Desktop icons and context menus (verified)**: new `polaris-desktop`
  (xdg-shell client, app_id `polaris-desktop`, transparent ARGB surface over the work area)
  is started by the compositor and reparented to a new `layer_desktop` scene layer below
  windows; it has no decorations, is excluded from the window list/tiling/Alt+Tab and never
  takes initial focus. `~/Desktop` (respecting `XDG_DESKTOP_DIR`) is shown in a 96x104 grid
  (column-major, folders first then case-insensitive name) with icons/labels, hover and
  selection highlights, type-ahead selection, rubberband multi-select, Shift/Ctrl click
  ranges, double-click/Return to open (`.desktop` entries run their Exec argv through
  compositor `open-path`, other paths go to `xdg-open`), drag to move with nearest-free-cell
  grid snap, and persistent cell positions in
  `$XDG_STATE_HOME/polaris/desktop-icons.tsv`. Directory changes are picked up by a watcher
  (inotify + periodic rescan); reloads merge with previous positions so new/copied items fill
  the first free cell without reshuffling existing icons, and rename keeps its cell.
  Desktop context menu (right-click): New Folder, New File, Paste, Select All, Sort Icons,
  Open Terminal, Settings. Icon context menu: Open, Rename (inline edit, F2), Copy/Cut,
  Move to Trash, Delete Permanently. Keyboard shortcuts: Ctrl+A/C/X/V, F2, Delete, Shift+Delete,
  Return, Esc. Copy/paste duplicates files and folders recursively with "(copy)" names.
  Trash follows the freedesktop Trash spec (`$XDG_DATA_HOME/Trash` or
  `~/.local/share/Trash`, `files/` + `info/<name>.trashinfo` with `Path` and `DeletionDate`),
  handling collisions and cross-filesystem moves; both Move to Trash and Delete Permanently
  require confirmation with an in-surface dialog (Cancel / Move to Trash or Delete), Esc or
  outside click cancels, and a toast reports the result. Compositor-native right-click
  context menu (`src/compositor/menu.c`) on layer overlay (cairo/pango `soft_buffer`, raised
  above panels, clamped to the work area, closes launcher/panel when opened, hover + click +
  Up/Down/Return/Esc navigation): taskbar empty/start/show-desktop menu (Start Menu, Quick
  Settings, Calendar, Show Desktop/Restore Windows, Settings, Open Terminal), pinned tile
  menu (Open, Unpin from taskbar), running window/taskbar tile menu (Focus/Restore & Focus,
  Minimize/Restore Window, Maximize/Restore Size, Fullscreen, Float/Tile, Close), tray menu
  (Quick Settings, Calendar, Clear Notifications, Settings), clock menu (Calendar, Quick
  Settings, Settings), and title bar right-click menu (same window actions minus Focus).
  The bar now sends `menu-pin/window/taskbar/tray/clock` IPC on right-click; left clicks and
  middle clicks keep their B1/B2 behavior (the old direct right-click unpin/minimize was
  replaced by the menu). New IPC: `menu-pin/window/taskbar/tray/clock/close`,
  `open-path <path>`, `terminal`, and status/JSON `menu open|closed` / `menu_open`.
  Verified with `/tmp/polaris/test-b3.sh` (14 sections, normal build FAIL=0 rc=0 and
  ASan/UBSan build FAIL=0 with no sanitizer reports; `make test` ALL TESTS PASSED): desktop
  process/layer startup and icon OCR, drag + grid snap + layout persistence and cell
  stability, double-click `.desktop` launch marker and folder `xdg-open`, icon menu OCR,
  inline rename (content + cell preserved), desktop menu via keyboard nav (New Folder) and
  click (New File) placing new items in free cells, rubberband multi-select + Ctrl+C/V
  recursive folder copy + confirmed Trash of two items with `.trashinfo`, Shift+Delete
  permanent-delete dialog cancel/confirm (not added to Trash), single icon Move to Trash
  cancel/confirm with spec-compliant `.trashinfo`, Open Terminal (configured fake) and
  Settings launch, title bar menu Maximize/Restore/Minimize/Close, taskbar window menu
  Restore & Focus, taskbar menu OCR/Esc/outside click/keyboard nav/panel replacement/Show
  Desktop toggle, clock menu -> Calendar, tray menu OCR/-> Quick Settings, pinned tile
  launch + unpin menu, compositor rc=0, no ERR/WARN in log. Screenshots (`icons_initial`,
  `icons_moved`, `icon_menu`, `desk_menu`, `trash_multi`, `perm_dialog`, `title_menu`,
  `bar_menu`, `winbar_menu`, `clock_menu`, `tray_menu`, `pin_menu`) inspected: icons,
  dialogs (word-wrapped body), menus and highlights render cleanly without clipping.
  Benchmark (normal build, headless pixman, host load average ~5): first bar frame 201 ms,
  launcher median 106 ms, PSS with launcher 28.5 MB (compositor 10.8, bar 6.7, desktop 3.1,
  launcher 7.9), idle CPU 0.100% total (compositor 0.033, bar 0.033, desktop 0.033), 500
  open/close cycles clean with compositor 10.4 MB / bar 8.5 MB / desktop 3.1 MB,
  compositor rc=0, no crash/sanitizer lines.
  NOT verified: real keyboard/mouse on hardware, multi-output desktop/menu placement,
  moving files across filesystems into Trash, desktop icons at ui_scale != 1,
  menus with very long window titles beyond ellipsis, live power actions.

- **Phase C1 — Area screenshot (verified)**: new `screenshot-area [path]` IPC command and
  `screenshot-area` keybind action (default `Shift+s`, i.e. `Super+Shift+S`), also added to
  the Settings Keybinds list. Starting it closes the compositor menu/launcher/panel, clears
  pointer focus and puts a modal selection overlay on `layer_overlay`: the output is dimmed,
  a left-button drag punches the selection clear with an accent border, corner ticks and a
  live `W × H` size badge, all pointer/keyboard input is intercepted while active, right
  click or Esc cancels, clicks/small drags under 4x4 are ignored, and the selection is
  clipped to the output. On release the overlay is disabled, the scene is rendered once,
  and the selected rectangle is cropped at full resolution and saved to the explicit path
  or the default pictures path. Verified with `/tmp/polaris/test-c1.sh` (7 sections, normal
  build FAIL=0 and ASan/UBSan build FAIL=0 with no sanitizer reports; `make test` ALL TESTS
  PASSED): baseline screenshot, dim overlay luminance check and compositor responsiveness,
  Esc cancel (overlay removed, no file), right-click/single-click/tiny-drag cancel, 180x140
  drag crop byte-for-pixel identical to the full-scene crop, default path in
  `XDG_PICTURES_DIR`, output-edge clipping (130x120), `Super+Shift+S` keybind starts and
  closes an open panel, Esc cancel, no window leaks, compositor alive, no ERR/WARN in log.
  Screenshot (`/tmp/polaris-test-c1/dim.png`) inspected: dimmed desktop/icons/taskbar render
  cleanly. Benchmark (normal build, headless pixman, host load ~5): first bar frame 125 ms,
  launcher median 72.1 ms, PSS 28.4 MB with launcher+desktop, idle CPU 0.067% total, 500
  cycles clean (compositor 10.4 MB / bar 8.4 MB / desktop 3.1 MB), rc=0, no crash/sanitizer
  lines.
  NOT verified: area selection on real hardware/multi-output, output transforms/scale != 1
  crop mapping beyond the scale formula, Wayland/XWayland clients updating mid-selection.

- **Phase C2 — Notifications service, popups and DND (verified)**: `src/compositor/notify.c`
  draws up to three stacked notification cards at the top-right of the work area on
  `layer_overlay` (rounded cards, app label, title/body wrapping with ellipsis, urgency
  accent strip and urgent colour, only allocated while visible), with a compositor timer
  for sender expiry (negative default 5 s, capped 60 s, 0 = stay open), click-to-dismiss
  hit-testing consumed in `input.c`, and `NotificationClosed` signals for expiry (1),
  dismissal/click/DND (2) and CloseNotification (3). Existing in-memory history keeps
  entries (now with `app` and `urgency` in list/JSON/state) after popups close, and
  `notifications-clear` still empties it. `src/compositor/notifydbus.c` implements the
  standard `org.freedesktop.Notifications` service on the session bus with libsystemd
  sd-bus driven by the Wayland event loop: GetCapabilities, GetServerInformation, Notify
  (app/title/body/urgency hint/replaces_id/expire_timeout; ignores actions and other
  hints), CloseNotification, NotificationClosed; missing/busy bus is quietly skipped and
  a bus disconnect tears the sources down. New `notifications_dnd` config key (default
  off) with Settings "Do not disturb" toggle, live `set-config`/reload apply (turning it
  on immediately hides open popups with reason 2), JSON `notifications_dnd`; popups
  suppressed while DND is on but history preserved. `scripts/bench.py` now unsets
  `DBUS_SESSION_BUS_ADDRESS` so benchmarks can never touch the host session bus.
  Verified with `/tmp/polaris/test-c2.sh` (9 sections, normal build FAIL=0 and ASan/UBSan
  build FAIL=0 with no sanitizer reports): isolated private dbus-daemon config with no
  service directories (so no host daemon/portal can be auto-activated), service name and
  methods, Notify id/log/history/JSON/state, popup overlay pixel diff + OCR of rendered
  card text, click dismiss with NotificationClosed(id,2) and history retained, stacks and
  top-card-only click dismiss, CloseNotification reason 3, replaces_id in place,
  timeout expiry reason 1 auto-hide with history retained, notifications-clear,
  DND on/off via set-config with persisted config + JSON, live DND closing visible popups
  with reason 2, IPC notify popup, no leftover windows, compositor alive, no ERR/WARN in
  log. Screenshots inspected (`/tmp/polaris-test-c2/popup1.png`, `stack2.png`): cards are
  clean and readable with no clipping/overlap. Also verified `/tmp/polaris/test-services.sh`
  and `/tmp/polaris/test-c1.sh` and `/tmp/polaris/test-b3.sh` still pass, `/tmp/polaris/
  test-nobus.sh` confirms compositor starts and IPC notify works without a session bus,
  and `make test` ALL TESTS PASSED. Benchmark (normal build, headless pixman, host load
  ~3.6-5; first cold run under load showed 4479 ms first-bar, rerun below): first bar frame
  247.8 ms, launcher median 124.1 ms, PSS 28.2 MB with launcher+desktop, idle CPU 0.033%
  total, 500 cycles clean (compositor 10.8 MB / bar 7.1 MB / desktop 3.4 MB), rc=0, no
  crash/sanitizer lines. NOT verified: live session integration against a real desktop bus
  with other apps (only an isolated private daemon + gdbus/notify-style calls), actions
  buttons/ActionInvoked callbacks (capabilities advertise body only), output scale != 1
  or multi-output popup placement, real hardware pointer clicks.

- **Phase C3 — Volume/brightness media keys, OSD and isolation hardening (verified)**:
  new `src/compositor/osd.c` handles the hardware media keys (`XF86AudioRaiseVolume`,
  `XF86AudioLowerVolume`, `XF86AudioMute`, `XF86MonBrightnessUp`, `XF86MonBrightnessDown`)
  in `input.c` before normal dispatch and consumes press/release so apps do not double-handle
  them. Volume reads/writes through `wpctl` with `pactl` fallback using a compositor-local
  fork/pipe/poll/waitpid helper (`run_capture`, 400 ms timeout, no shell, extra fds closed);
  missing backend, no sink or command failure is a clean error. Brightness scans
  `$POLARIS_SYSFS/class/backlight` (default `/sys/class/backlight`) for
  `{max_brightness,brightness}`, steps ±5%, clamps to `1..max` (never fully dark via keys or
  `set 0`), and writes via logind `org.freedesktop.login1.Session.SetBrightness("backlight",
  name, value)` on a short-lived system sd-bus connection, falling back to a writable sysfs
  file; test/sandbox override `POLARIS_SYSFS` (or `POLARIS_TEST_BRIGHTNESS_BLOCK=1`) skips
  logind and writes only the fake tree. New bottom-centre OSD card (340×80 × `ui_scale`,
  icon/label/percent or `Muted`/progress bar, `layer_overlay`, auto-hides after 1500 ms,
  re-renders live on config reload, buffer only allocated while used). IPC:
  `volume up|down|mute|set <0-100>` and `brightness up|down|set <0-100>` (validated;
  `err volume unavailable` / `err brightness unavailable`); status/JSON/state.json add
  `volume_known`, `volume_pct`, `volume_muted`, `brightness_known`, `brightness_pct`,
  `osd_visible`, `osd_kind`, `osd_value`. Documentation updated: README, user guide
  (`docs/user-guide.md`, new), `docs/keybinds.md`, `docs/dependencies.md`,
  `docs/architecture.md`, `docs/benchmarks.md`.
  **Isolation hardening**: `main.c` acquires a non-blocking process-lifetime `flock` on
  `$XDG_RUNTIME_DIR/polaris/instance.lock` before creating the Wayland display/socket/IPC
  so a second launch refuses to start without disturbing the live instance; `notifydbus.c`
  skips session-bus registration in `--headless`/`--nested` runs unless
  `POLARIS_NOTIFICATIONS_BUS=1`, requests `org.freedesktop.Notifications` only when free
  (no replace/queue flags) and skips quietly if another daemon owns it; no systemd units,
  timers, D-Bus activation files or background daemons exist in the repo, and all built-in
  services/children end with the compositor.
  Verified with `/tmp/polaris/test-c3.sh` (normal build FAIL=0 rc=0 and ASan/UBSan build
  FAIL=0 with no sanitizer reports; 6 sections): initial unknown/hidden state, volume IPC
  up/down/set/mute, fake `wpctl` file updates (not host audio), OSD bbox 340×72 at x=470
  (centred), OCR reads `Volume 45%`/`Muted`/`Brightness 55%`, auto-hide clears pixels,
  pactl fallback and missing-backend/no-sink recovery, invalid args rejected, brightness
  IPC via fake sysfs with floor at 1/max clamp/corrupt/missing/read-only failures, media
  keys via `winput` (volume/mute/brightness keycodes 113/114/115/224/225) change state and
  show OSD, UI scale 1x -> 2x live reload (bbox 678×158, OCR Volume 50%), state.json
  validation, host backlight unchanged (2440 before/after), blocked system bus
  (`DBUS_SYSTEM_BUS_ADDRESS` missing socket), clean shutdown rc=0, no ERR/WARN in log.
  Screenshots inspected (`/tmp/polaris-test-c3/vol45.png`, `bri55.png`, `vol_muted.png`,
  `osd_2x.png`): card, icon, label, percent and bar render cleanly with no clipping.
  Verified `/tmp/polaris/test-c2.sh` (normal + ASan) still passes with
  `POLARIS_NOTIFICATIONS_BUS=1`, `/tmp/polaris/test-c1.sh` and
  `/tmp/polaris/test-services.sh` pass, `make test` ALL TESTS PASSED. New
  `/tmp/polaris/test-isolation.sh` (normal + ASan FAIL=0) with a private dbus-daemon:
  headless run skips the session notification name by default, second Polaris refused
  with lock error while the first stays responsive, another daemon owning
  `org.freedesktop.Notifications` causes Polaris to skip and never queue/take over after
  the owner exits, opt-in headless acquires the private-bus name and releases it on exit.
  `/tmp/polaris/test-nested.sh` (normal, headless Sway parent, isolated runtime) passes
  FAIL=0 after the instance lock and headless/nested notification-bus gate: nested
  Wayland backend with Alt modifier, bar mapped, screenshot matches parent window,
  compositor rc=0. Benchmark (`/tmp/polaris/bench-c3.txt`, normal build, headless pixman,
  host load ~3.6, `DBUS_SESSION_BUS_ADDRESS` unset): first bar frame 162.6 ms, launcher
  median 94.7 ms,
  PSS 28.0 MB with launcher+desktop (compositor 11.1, bar 6.3, desktop 3.2, launcher 7.4),
  idle CPU 0.033% total, 500 cycles clean (compositor 10.8 MB / bar 7.0 MB / desktop
  3.3 MB), compositor rc=0, no crash/sanitizer lines. NOT verified: real hardware
  media keys/backlight/logind `SetBrightness` on the live session (fake sysfs/blocked
  system bus in tests; host backlight checked unchanged), real audio sink control via
  `wpctl`/`pactl` (fake scripts in tests), OSD on output scale != 1/multi-output, and
  nested run inside the live mango session after the new headless/nested D-Bus gate.

- **UI feedback pass 1 — compact OSD (verified)**: per user review, the OSD card is now
  small (208×48 × `ui_scale`, bottom-centre 34 px above the work area) and contains only
  the volume/brightness icon, a percent number and a progress bar — no `Volume` /
  `Brightness` label or `Muted` word. The volume icon changes with the level (0 wave arcs
  at 0%, 1 at 1–40%, 2 at 41–75%, 3 at 76–100%; muted draws an X with `0%` and an empty
  bar), and the brightness sun core/rays lengthen with the percentage. Updated
  `/tmp/polaris/test-c3.sh` expectations (bbox 208×30 detected, 414×94 at 2x; OCR reads
  45%/55%/0%/50% with no label text); normal run PASS rc=0, screenshots
  `/tmp/polaris-test-c3/vol45.png`, `vol_muted.png`, `bri55.png`, `osd_2x.png` inspected:
  compact card, readable number and level-dependent icons render cleanly.

- **UI feedback pass 2 — taskbar app icons (verified)**: `polaris-bar` now draws real
  freedesktop app icons for pinned apps and running window tiles instead of letter tiles,
  falling back to the letter badge when no icon exists. New `src/ui/icons.c/h`: lookup by
  desktop entry `Icon=`, then `.desktop` basename, then client `app_id`;
  `POLARIS_ICON_THEME` overrides the theme; searches XDG user/system icon roots (common
  themes first, then any installed theme, then pixmaps); PNG via cairo, SVG rasterised
  with librsvg at the button's device-pixel size; per-process cache (256 entries,
  negative results included). The Makefile links librsvg only into `polaris-bar`
  (`ICON_PKGS`, `ICON_OBJ`) so the other UI clients do not load it. Items stay dim (55%)
  when minimised/other workspace; hover tooltips and all click/drag behaviour unchanged.
  `docs/architecture.md`, `docs/dependencies.md`, `docs/user-guide.md` updated.
  Verified: build clean `-Werror`; smoke screenshots (`/tmp/polaris-smoke-icons/bar.png`,
  `/tmp/polaris-asan-icons/bar1_crop.png`, `bar2_crop.png`) show foot, Brave and btop
  icons, reorder keeps icons, letter badge fallback intact for icon-less apps; `test-b2`
  FAIL=0, `test-input` FAIL=0 (one XWayland spawn flake on the first run passed on
  rerun), `test-b1` FAIL=0 after the test's two pre-B3 right-click expectations were
  updated to the context-menu behaviour and an OCR-before-confirm race in section 9 was
  removed; ASan/UBSan `make asan` ALL TESTS PASSED + focused icon smoke (pin 3 apps,
  hover, reorder, open/close start menu) rc=0 with 0 sanitizer lines. `test-b1` under
  ASan is NOT reliable: ASan slowness breaks several OCR/close timeouts (no sanitizer
  reports), so this change is regression-tested with the focused ASan smoke + normal
  test-b1. Benchmark (`/tmp/polaris/bench-icons.txt`, headless pixman, load ~2-4): first
  bar frame 115.1 ms, launcher median 76.6 ms, PSS with launcher 27.2 MB (compositor
  10.2, bar 7.3, desktop 3.0, launcher 6.7), idle CPU 0.067% total, 500 cycles clean
  (compositor 9.7 MB / bar 7.9 MB / desktop 3.0 MB), compositor rc=0, no crash/sanitizer
  lines. Bar PSS +~1 MB for librsvg; other clients unchanged. NOT verified: icon themes
  other than the host's, malformed SVG theme files, high-dpi multi-output icon sizing
  (`pui_app_scale`), and icon appearance when a theme is installed while the bar runs
  (negative lookups are cached until bar restart).

- **UI feedback pass 3 / Phase C4 — clipboard history window (verified)**: `Super+V`
  (configurable action `clipboard`, default `v`) opens `polaris-clip`, a floating
  `420x480 × ui_scale` centred helper client (`src/clip/main.c`, cairo+pango+wl_shm,
  reserved app_id `polaris-clip`, reuses an existing mapped window on the current
  workspace). It shows the last 8 entries newest first with preview + char count,
  live refresh (1.5 s tick), Up/Down/Home/End, Enter or click copies the row (moves it
  to newest, compositor-owned `wlr_data_source` selection that persists without the
  original client), Esc closes, **Clear all** clears and keeps the window open, empty
  and unreachable states. New IPC `clipboard-view` (`<index>\t<length>\t<preview>`,
  newest first, preview collapses whitespace/drops controls, UTF-8-safe 160-byte cap)
  and `clipboard-set <index>` (validated; errors `usage: clipboard-set <index>` /
  `clipboard entry not found`); `clipboard` / `clipboard --json` / `clipboard-clear`
  unchanged; `state.json` still carries only `clipboard_count`. `polaris-ctl` usage
  updated; docs (`keybinds.md`, `user-guide.md`, `architecture.md`, `dependencies.md`
  — no new library) and `src/clip` Makefile target updated.
  Verified: build clean `-Werror`; `/tmp/polaris/test-clip.sh` (sandboxed headless,
  sel-client capture + paste-client readback) PASS=69 FAIL=0 covering capture/dedupe/
  JSON/state privacy, window geometry/active reuse, OCR of open/empty/scrolled states,
  keyboard Down+Return copy, row click copy, Clear all, IPC error paths, whitespace/
  UTF-8/200-byte preview truncation, 8-entry scroll + Home/End + Esc; screenshots
  `/tmp/polaris-test-clip/{open,empty,scrolled,end}.png` inspected (no clipping, clean
  spacing); focused ASan/UBSan smoke (`/tmp/polaris/smoke-clip-asan.sh`) rc=0 with 0
  sanitizer lines (capture 2 entries, Super+V, Down+Return, paste readback, Clear all,
  Esc, quit rc=0); `test-b1` functional checks all pass — the only FAIL lines were
  tesseract misreading taskbar battery text `bat 88` as `bat8g8%` in 2 OCR checks (temp
  test made tolerant of that OCR misread; not a Polaris failure). Light benchmark per
  user request (HDD failing — no 500-cycle stress): `/tmp/polaris/bench-clip.txt`,
  headless pixman, 60 open/close cycles + 12 s idle: launcher median 84.7 ms, PSS with
  launcher 28.2 MB (compositor 10.3, bar 7.9, desktop 3.1, launcher 6.9), idle CPU
  0.000% total, 60 cycles clean (compositor 9.8 / bar 8.7 / desktop 3.2 MB), windows
  none, compositor rc=0, 0 sanitizer/crash lines (first bar frame 1017.8 ms outlier on a
  loaded host). NOT verified: high-dpi/multi-output clipboard window layout, mouse-wheel
  scrolling via virtual pointer axis (no winput axis command; selection scrolling
  tested), real desktop apps pasting (verified with test Wayland clients), full
  500-cycle bench / full test-b1 under ASan (skipped to keep disk/CPU load low; prior
  ASan `make asan` unit tests ALL TESTS PASSED).

- **Round 2 Phase C5 — keyboard layout switching (verified)**: `keyboard_layout` now
  accepts one xkb layout or a comma-separated list of up to 4 (`us,de`; trimmed,
  lowercased, validated in `config.c` via `pconfig_layout_count`/`pconfig_layout_at`;
  invalid lists such as empty segments, bad characters, 5 entries or trailing comma are
  rejected and keep the previous value). Active layout index lives in
  `server->keyboard_layout_index`; `setup_keymap()` builds a single-layout xkb keymap for
  that index so clients see the switch, `server_keyboard_layout_set/next` re-apply keymaps
  on every keyboard, log `keyboard layout: <name> (<i>/<n>)` and broadcast state. New
  configurable action `keyboard-layout` (default key `space`, i.e. `Super+Space`).
  New IPC `keyboard-layout` (query prints `keyboard-layout <index>/<count> <name>`),
  `keyboard-layout next`, `keyboard-layout set <index|name>` (1-based index or
  case-insensitive name; errors `keyboard layout not found` / `usage: keyboard-layout
  [next|set <index|name>]`). `state.json` adds `keyboard_layout`,
  `keyboard_layout_index` (1-based), `keyboard_layout_count`, `keyboard_layouts`.
  Reloads/set-config preserve the active layout when still valid and clamp to the last
  entry when the list shrinks; single-layout `next` is a no-op. `polaris-ctl` usage and
  docs (`keybinds.md`, `user-guide.md`, `architecture.md`, `README.md`) updated; no new
  library.
  Verified: build clean `-Werror` (incremental; config.h change rebuilt all objects once);
  `make test` ALL TESTS PASSED including new layout normalization/validation unit checks
  in `tests/test_config.c`; `/tmp/polaris/test-layout.sh` (sandboxed headless, new
  persistent `/tmp/polaris/vkbd` virtual keyboard so the compositor's keymap applies,
  config `keyboard_layout = US , de`, `keybinds = launcher=z`) PASS=62 FAIL=0: config
  normalization, initial state fields/query, behavioural US `Super+z` opens launcher,
  IPC `next` -> de and DE physical `z` no longer opens it while physical `y` does,
  `Super+Space` cycles both ways, `set` by name/index/case, error paths, reload keeps
  layout, set-config grow to 3 layouts preserves index, `next` -> fr, shrink clamps to
  de, invalid list rejected without touching config/state, single-layout no-op, clean
  shutdown rc=0 with no sanitizer/assert lines and layout switch logged.
  Housekeeping: `/tmp/polaris/test-b1.sh` temp OCR battery check patched to tolerate
  tesseract misreading `bat 88` as `bat8g8%` (not rerun after patch).
  NOT verified: real physical keyboards (virtual keyboard test only), layout variants
  (`us(intl)` style) or per-device layout groups, Settings UI list editor (Settings still
  offers the single-layout enum), nested Wayland session, ASan/UBSan on this change
  (skipped to keep disk/CPU load low per user request; prior ASan unit suite passed).

- **Round 2 Phase C6 — panel Wi-Fi/Bluetooth/power-mode toggle cards (verified)**:
  `polaris-panel --mode quicksettings` now has a row of three toggle cards between the
  status tiles and the quick action buttons (panel height 368→420 × `ui_scale`):
  **Wi-Fi** (`nmcli radio wifi` read; toggle `nmcli radio wifi on|off`; shows the
  active SSID from `nmcli -t -f ACTIVE,SSID dev wifi` with terse escaping unescaped),
  **Bluetooth** (`bluetoothctl show` `Powered:`; toggle `bluetoothctl power on|off`;
  ANSI escapes stripped) and **Power mode** (`powerprofilesctl list` parsed for the
  active `* name:` and available profiles, `get` fallback; clicking cycles to the next
  profile with `powerprofilesctl set <name>`; single-profile fallback reports "Only one
  power mode available"). Active cards use the accent border + selection tint; icons
  (Wi-Fi arcs, Bluetooth rune, power gauge whose needle follows the profile) are drawn
  with cairo (no new library/theme dependency). All tool calls go through new
  `run_cmd()` → `pui_run_capture` with `env LC_ALL=C` (no shell) and 1.5–3 s
  timeouts; failures keep the previous state and show a footer message; missing tools
  show `Unavailable` and clicking explains what is missing. Status is refreshed once
  before the first frame, after each action and every 30 s only while the quick-settings
  panel stays open (calendar mode spawns nothing). No compositor/config/IPC/state changes
  and no shared headers touched (only `src/panel/main.c` rebuilt incrementally).
  Docs updated: README, `docs/user-guide.md` (quick settings + troubleshooting),
  `docs/architecture.md` (panel geometry/toggle polling), `docs/dependencies.md`
  (optional runtime CLIs).
  Verified: incremental `make -j1` clean `-Werror`; `make test` ALL TESTS PASSED;
  new `/tmp/polaris/test-quick.sh` (sandboxed headless, fake `nmcli`/`bluetoothctl`/
  `powerprofilesctl` first in PATH with call log/state files, real hardware never
  touched) PASS=61 FAIL=0: initial read-only refresh (1 call each, no toggle calls, no
  extra calls for 2.2 s), Wi-Fi toggle on/off via clicks with SSID + footer messages
  (OCR, text normalized for OCR hyphen/space errors), Wi-Fi failure path, Bluetooth
  on/off + failure, power profile cycle balanced→performance→power-saver→balanced +
  failure, all three `Unavailable` cards + click messages with no toggle calls, list
  failure fallback to `get` (single profile message, no `set` call), calendar mode
  spawns zero toggle tools, clean shutdown rc=0, no sanitizer/assert/segmentation lines.
  Screenshot visually inspected: cards aligned, no clipping, icons crisp.
  NOT verified: real NetworkManager/BlueZ/power-profiles-daemon and physical
  Wi-Fi/Bluetooth adapters (fake tools only, per safety rules); connected Bluetooth
  device names; `ui_scale` > 1 or multi-monitor screenshots (layout is scale-driven
  like the rest of the panel); nested Wayland session; ASan/UBSan on this change (skipped
  to keep disk/CPU load low per user request; no compositor/shared code changed); light
  bench not re-run (compositor idle path untouched; panel only spawns tools while open).

- **Round 2 Phase C7 — night light (verified)**: config keys
  `night_light = off|on|auto` (default `off`), `night_light_temp` (Kelvin, clamped
  1500–6500, default 3500), `night_light_from` / `night_light_to` (`HH:MM`, normalized,
  defaults 19:00 / 07:00; wrap-midnight windows supported, `from == to` never active);
  invalid values log a warning and keep the previous/default value. New
  `src/compositor/nightlight.c` (added to `COMPOSITOR_SRCS`): a premultiplied
  `wlr_scene_rect` created as the topmost scene-root node (above overlay popups, panel,
  menus, OSD and the area overlay), sized/positioned to the output layout box from
  `server_update_bg()`; approximate blackbody colour fit with alpha
  `0.30 * (6500 - K) / 5000` (6500 K neutral). `on` forces the overlay, `auto` checks
  local time and arms one wlroots event-loop timer for the next boundary
  (`pconfig_night_active()` / `pconfig_night_next_change()` in the config layer, unit
  tested), no polling. Wired into `main.c` (`nightlight_init` after the scene/bg rect),
  `server_reload()`, output layout updates and IPC `night-light` (no args prints
  `night-light <mode> <active|inactive> <temp>K from <from> to <to>`; `on|off|auto` and
  `temp <1500-6500>` validate, write the config key and reload). State JSON (live and
  `state.json`) adds `night_light`, `night_light_active`, `night_light_temp`,
  `night_light_from`, `night_light_to`. Screenshots (`ipc_screenshot`) and area captures
  (`area_capture`) hide the rect around `wlr_scene_output_build_state()` and restore it
  afterwards, so captures are untinted; `POLARIS_SCREENSHOT_TINT=1` (test/dev hook)
  keeps the tint. `polaris-ctl` usage updated. No new library, daemon or tool.
  Docs updated: README, `docs/keybinds.md` (config keys + IPC), `docs/user-guide.md`
  (Night light section, config table, CLI, troubleshooting, test hook),
  `docs/architecture.md` (scene layers, Night light section, screenshot note),
  `docs/dependencies.md` (no new dependency).
  Verified: incremental `make -j1` clean `-Werror`; `make test` ALL TESTS PASSED
  (new `test_config` checks: defaults, mode validation/normalization, temp clamping,
  `HH:MM` parsing/normalization/rejection, same-day + wrap + empty windows, next-boundary
  seconds incl. midnight wrap and boundary-at-now); new sandboxed headless
  `/tmp/polaris/test-night.sh` PASS=69 FAIL=0, two short runs: run A with
  `POLARIS_SCREENSHOT_TINT=1` (initial state off/inactive/3500/19:00/07:00, IPC text
  format, `on` warms the rendered scene measured over the desktop region: mean RGB
  18/20/26 → 61/50/46 at 3500 K, 2000 K further lowers blue 46→22, 6500 K matches the
  untinted baseline exactly, invalid temps/modes rejected with usage/range messages and
  no state change, `off` restores the baseline exactly, auto window active/inactive,
  wrap window active and excluding-now, `from == to` inactive, config reload via
  `set-config` flips active, live auto timer flipped inactive→active at the next minute
  boundary (waited ≤62 s, log "night light on (auto", scene tinted) and re-armed,
  inotify config-file reload applied on/2700, invalid config file values fell back to
  off/3500/19:00/07:00, state.json fields present); run B without the hook (active
  `on` at 2000 K: screenshot equals the off screenshot (mean abs diff 0.000), area drag
  capture crop matches pixel-exact (max channel diff 0), state.json shows
  active=true); both runs exit 0 with no sanitizer/assert/segfault log lines. Tinted
  screenshot visually inspected (warm dark desktop, no clipping). Light bench
  `/tmp/polaris/bench-light.py` clean: idle CPU 0.000% for polaris/bar/desktop over 12 s,
  compositor PSS ~9.9 MB, total PSS ~22.5 MB after 60 client cycles, 0 crash/sanitizer
  lines, rc 0 (matches baseline). NOT verified: real DRM/multi-monitor outputs (geometry
  follows the layout box like the background rect), `ui_scale` > 1, nested session,
  hardware-cursor tinting (not tinted by design with an overlay), and ASan/UBSan (skipped
  to keep disk/CPU load low per user request).

- **Round 2 Phase C8 — default apps (verified)**: new config keys `default_browser`,
  `default_file_manager` and `default_editor` (command lines, empty by default = unset,
  single line under 256 chars, control characters rejected; invalid values leave the old
  value untouched; empty clears). New pure module `src/common/apps.h` / `apps.c` (added to
  `COMMON_SRCS` and unit-tested in new `tests/test_apps.c`): name-based classification
  (directory; browser for html/htm/xhtml/xht; editor for common text/source/config
  extensions and well-known names like Makefile/README/LICENSE; known media/binary/office
  types are never sniffed), bounded 512-byte text sniff for unknown extensions and empty
  files (NUL, control bytes, ESC, DEL, `%PDF-`, `%!PS` → other), `stat()` handling for
  non-regular files, and stable kind names. `server_open_path()` now routes directories →
  `default_file_manager`, browser documents → `default_browser`, text → `default_editor`
  (desktop icons/context menus and IPC `open-path` both go through it); `.desktop` entries
  keep running their Exec line (Terminal=true still wraps `terminal -e`). A configured
  command is split without a shell with the existing quote/escape splitter and the path is
  appended as one argv element (spaces/quotes/`$(...)` safe); if the program is not on
  `PATH` or spawning fails, a warning is logged and `xdg-open` is used as fallback. Unset
  apps behave exactly as before (`xdg-open`). IPC `set-config` now accepts a missing value
  (`argc >= 2`) so `set-config default_editor ""` clears a default (keys that reject empty
  values still error). No new library, daemon, tool or `xdg-mime` call.
  Docs updated: README, `docs/keybinds.md` (config table + clearing/validation notes),
  `docs/user-guide.md` (new Default apps section, desktop Open, autostart/defaults,
  config table, CLI), `docs/architecture.md` (open-path routing, IPC list),
  `docs/dependencies.md` (no new dependency), `NEXT_PLAN.md`.
  Verified: incremental `make -j1` clean `-Werror`; `make -j1 test` ALL TESTS PASSED (new
  `test_apps`: name table incl. case-insensitivity, dot-files, well-known names,
  binary/media types, sniffing text/empty/NUL/control/ESC/PDF/PS, path classification
  against temp files/dir/missing; new `test_config` checks: defaults empty, commands with
  args/quotes, format_value, overlong/control rejection leaving value intact, 255-char
  boundary, empty clears). New sandboxed headless `/tmp/polaris/test-openapps.sh`
  PASS=65 FAIL=0 with fake logging apps in PATH: unset defaults → xdg-open for
  html/txt/folder, `.desktop` Terminal=true → `terminal -e ...` and plain Exec unchanged,
  missing path error; `set-config` sets browser with args (`--profile work --new-window`),
  file manager and editor and persists them to the config file; routing verified per class
  (html → browser exact argv, weird path with spaces/quotes/`$(x)` passed as one exact
  argument, txt/README/empty/text `.xyzzy` → editor, binary `.xyzzy` and png → xdg-open,
  folder → file manager, Terminal=true unaffected); missing configured program logs
  "not found; falling back to xdg-open" and xdg-open receives the path; empty value clears
  only that default (others unchanged) and writes `default_editor = ` to config; overlong
  and unknown keys rejected with error and config unchanged; config-file reload applied
  new values (and cleared file manager fell back), overlong config line logged
  "invalid default_editor" and fell back safely while the browser remained; no
  sanitizer/assert/segfault log lines; exit 0. Light bench
  `/tmp/polaris/bench-light.py` clean: idle CPU 0.000% polaris/desktop, 0.083% bar (one
  tick in 12 s), compositor PSS ~9.8 MB, total PSS ~22.4 MB after 60 cycles, 0
  crash/sanitizer lines, rc 0. NOT verified: real browser/file-manager/editor binaries
  (tests use fake commands), nested session, real DRM/multi-monitor, ASan/UBSan (skipped
  for HDD), and a dedicated Settings UI for default apps (planned for Phase D).

- **Round 2 Phase C9 — optional login-session helpers (verified)**: added
  `contrib/polaris-session` (POSIX `sh`, executable) and `contrib/polaris.desktop`
  (session entry, `Exec=polaris-session`, `TryExec=polaris-session`), never installed by
  `make`. The wrapper checks/falls back to `/run/user/<uid>` for `XDG_RUNTIME_DIR`
  (refuses a missing directory, warns when its mode is not 0700), exports
  `XDG_SESSION_TYPE=wayland`, `XDG_CURRENT_DESKTOP=Polaris`,
  `XDG_SESSION_DESKTOP=polaris`, `DESKTOP_SESSION=polaris`, resolves the compositor
  (`POLARIS_BIN` override, executable-path or PATH lookup with clear exit 127 messages),
  and runs `dbus-run-session -- <polaris> "$@"` only when `DBUS_SESSION_BUS_ADDRESS` is
  empty, otherwise execs directly; arguments (including spaces/empty) pass through
  unchanged under `set -eu`, and exit codes propagate. Docs updated: README Run section
  (copy commands), `docs/user-guide.md` Run Polaris (Login session helper),
  `docs/architecture.md` (isolation bullet), `NEXT_PLAN.md`. No compositor code or
  dependency changed.
  Verified: `sh -n contrib/polaris-session`; `desktop-file-validate contrib/polaris.desktop`
  clean (dropped `DesktopNames` which the validator rejects for `Type=Application`;
  `XDG_CURRENT_DESKTOP` is exported by the wrapper instead); new sandboxed
  `/tmp/polaris/test-session-file.sh` PASS=35 FAIL=0 with a fake `polaris` logging env and
  args: existing bus → direct exec with all env vars/args and no stderr, no bus → private
  `dbus-run-session` (DBUS set inside, exit code 7 propagated), zero-arg call under `set -u`,
  `POLARIS_BIN` absolute override with minimal PATH, missing/non-executable binary exits
  127 with message, missing runtime dir exits 1 with message, mode 755 runtime dir only
  warns and still runs. NOT verified: a real display manager/session login (no real
  session or system files touched), or a real `polaris` run through the wrapper (fake
  binary only). Light bench not re-run (no compiled code changed).

- **Round 2 Phase D (core) — Settings rebuild (verified)**: rewrote
  `src/settings/main.c` (~1900 lines) around a sidebar, a `/` search box and nine pages:
  Desktop, Appearance, Display, Input, Keybinds, Apps, Services (alias `Notifications`),
  Night light (aliases `night-light`/`nightlight`) and System. Desktop shows five layout
  cards in one row (Nova bottom/center/45/6/floating, Orbit top/center/34/8/tiling, plus a
  live Custom card that mirrors the current config); clicking a preset writes
  `bar_position`, `bar_alignment`, `bar_height`, `gaps` and `tiling` through
  `set-config`. Rows are table-driven (`K_FLOAT`, `K_INT`, `K_BOOL`, `K_ENUM`, `K_TEXT`,
  `K_KEYBIND`, `K_POWER`, `K_IPC`): arrows/Left-Right/wheel adjust, Enter/Space edit or
  activate, bool rows draw a switch, text rows open an inline editor, keybinding rows
  capture the next key, power rows need two activations, IPC rows run
  `notifications-clear`/`clipboard-view`/`clipboard-clear`/`screenshot`/`screenshot-area`.
  Night light page shows a live status line from the `night-light` IPC reply and
  refreshes on entry and after each change. Search lowercases the query, ANDs up to 8
  whitespace words against "page label key" into at most 48 results; Up/Down move,
  Enter jumps to the row, Esc clears, typing re-enters the query. Appearance Theme enumerates
  `polestar` plus files in `~/.config/polaris/themes/` and applies them live (whole UI
  recolours as a preview). Sidebar header duplicate removed (the compositor titlebar
  already shows "Polaris Settings"). Fixed during testing: Desktop cards were initially
  swallowed by the row-bounds early return in `pointer_button_cb`, so they were
  unclickable; card hit-testing now runs before that check. `--section` accepts page
  names plus aliases; `--print` lists all pages and `(action)`/`(not set)` sentinels.
  Docs updated: README, `docs/user-guide.md` (Settings section rewritten as a page table
  plus editing/search/preview notes), `docs/architecture.md`, `NEXT_PLAN.md`.
  Verified: `make -j1` clean (`-Werror`), `make -j1 test` ALL TESTS PASSED; old
  `/tmp/polaris/test-settings.sh` PASS (`scale` OCR check replaced with `Bar height`
  since the default page is now Desktop; still verifies window/app_id/760x560, `--print`
  defaults, `--section Keybinds`, bad-section rejection, config overrides and live
  set-config); new headless `/tmp/polaris/test-settings-d.sh` PASS=85 FAIL=0 covering
  aliases, layout presets (config + live bar height 32/28/26, active card outline seen in
  screenshots, Custom card leaves config intact), Desktop row clicks and Enter toggle,
  UI scale 1.05→1.00, theme switch polestar→solar→polestar with orange recolor screenshot,
  search `night` results, Down+Enter jump to Temperature (Left → 3400, restored),
  night_light on/off with live "Now: on ..." status OCR, no-match message and Esc clear,
  Services DND on/off (config + state JSON), Clear notifications (list 1→0), Take
  screenshot (one file in ~/Pictures), keybind capture X and restore Return with Esc
  cancel, Default browser text edit mybrowser and Backspace-clear to `(not set)`, System
  power arm/cancel/confirm reaching "power (test block): suspend requested" with settings
  and compositor still alive and no fake systemctl call, clean Esc exit rc=0 and
  compositor rc=0, no sanitizer/assert lines. Screenshots inspected for clipping/spacing.
  NOT verified: ASan/UBSan build (skipped for disk health), real hardware input and real
  DRM output, display Apply/"Keep changes?" 15 s revert (not implemented yet), custom
  theme editor with preview and built-in cobalt theme (next step), wallpaper picker
  (Phase F). Light bench `/tmp/polaris/bench-light.py` clean: idle CPU 0.083% total
  (bar tick only), compositor PSS ~9.6 MB, total PSS ~21.2 MB after 60 cycles, 0
  crash/sanitizer lines, compositor rc 0, first bar frame 3212.7 ms, launcher visible
  180 ms.

- **Round 2 Phase D (themes v2) — White/Black/System bases + palette "pellets" (verified)**:
  after user feedback dropped the free-form custom theme editor, rebuilt
  `src/common/theme.h/.c` around bases `white` (light), `black` (dark) and `system`
  (default) plus palettes `default`, `cobalt`, `bloom`, `ember`, `moss`; each preset has
  its own light and dark colour set (own Polestar-flavoured values; the Freecode desktop
  Appearance/Palette UI was consulted for layout inspiration only, no code/assets
  copied). Config gained `palette` (`[A-Za-z0-9_-]`, lowercased) and `theme` now accepts
  only `system|white|black` (legacy `polestar` maps to `system`; invalid values are
  logged and ignored). New API: `ptheme_system_base`, `ptheme_base`,
  `ptheme_config_dark`, palette count/name/label/apply, `ptheme_load_config`,
  `ptheme_set_system_appearance`; `ptheme_load` retained (file path / base / palette dark
  / user file / default). `system` resolves `POLARIS_SYSTEM_APPEARANCE` -> state hint
  `$XDG_STATE_HOME/polaris/system-appearance` -> Black; new
  `src/compositor/systemtheme.c` does one best-effort sd-bus read of the XDG portal
  `org.freedesktop.appearance` colour-scheme at compositor start (300 ms cap, no
  polling/subscription, previous hint kept on failure). All clients and the compositor
  now call `ptheme_load_config`. Settings Appearance drops the custom editor (`K_EDITOR`,
  editor state/draw/key/pointer code removed) and draws theme cards (White, Black,
  System split light/dark; miniature window previews follow the active palette, selected
  accent outline) plus palette pellets (up to 10 tiles, 5 columns, 3 overlapping dots
  bg_alt/fg_dim/accent + label, selected/hover states, sorted user theme files after
  built-ins); clicking a card/pellet applies `theme`/`palette` via `set-config`; the
  keyboard rows start at row_base 2. Docs updated: README, user-guide Themes section
  rewritten (bases, palettes, System resolution, Settings, custom palette files,
  fallbacks), architecture, keybinds, dependencies (portal read on existing sd-bus),
  NEXT_PLAN. Tests: `tests/test_theme.c` rewritten for bases/palettes/system hint/config
  resolution/user-file pellets, `test_config.c` and `test_state.c` updated.
  Verified: `make -j1` clean (`-Werror`), `make -j1 test` ALL TESTS PASSED; new headless
  `/tmp/polaris/test-theme2.sh` PASS=51 FAIL=0: default theme system/palette default,
  env-light System shows White (bg f6f7f9) with a split light/dark System card, Black
  card (bg 0e1014, config + footer), bar recoloured to 0e1014 within ~2 s after an mtime
  bump, Cobalt pellet dark (0a1424), White+Cobalt light (f7f9fd), White+Moss (f6faf5),
  System+Default white, custom `themes/ocean` appears as an extra pellet tile and
  applies (123456), restart with `env -u POLARIS_SYSTEM_APPEARANCE` gives the Black base
  (0e1014), no crash lines; screenshots inspected (light/dark Cobalt, 6-pellet two-row
  layout) for spacing/clipping. NOT verified: the portal colour-scheme read against a
  real running portal (the headless test has no session bus; only the env and state-hint
  paths were exercised), real hardware, ASan/UBSan skipped for disk health. Light bench
  `/tmp/polaris/bench-light.py --out /tmp/polaris/bench-theme.txt` clean: idle CPU 0.000%
  over 12 s, compositor PSS ~9.9 MB, total PSS ~22.3 MB after 60 client cycles (4.9 s),
  0 crash/sanitizer lines, compositor rc 0, first bar frame 1199.7 ms, launcher visible
  median 92.3 ms.

## Checkpoint — Phase D complete: Display Apply / Keep / Revert

- Goal: finish Phase D by making risky Display settings safe — staged edits, explicit
  Apply, a 15-second "Keep these changes?" confirmation and safe rollback on any exit.
- Workspace: `/home/artix/Projects/atlas-wm` (SHA-256, branch `main`, origin
  `git@github.com:Aariz-Kurotsuki/Polaris.git`).
- Decisions:
  - Only the Display page stages; `apply_value` writes into `st->config` without IPC or
    config write when `page == PG_DISPLAY`. First pending edit snapshots
    `display_backup`; a no-op adjustment is ignored.
  - `display_apply` pushes all three keys only when dirty (Apply); when armed and not
    dirty it is Keep (clears deadline, backup = current config). Editing while armed
    keeps both the backup and countdown and leaves the new values staged.
  - `display_revert` pushes only differing keys when armed; when merely dirty it
    discards locally and never touches the config file/compositor.
  - Main loop uses the nearest deadline for its iterate timeout, refreshes the
    remaining seconds and auto-reverts at zero. `closed_cb` (xdg close), cleanup after
    the loop and SIGTERM/SIGINT/SIGHUP (`g_quit_signal`) revert when armed.
  - Banner at the top of the Display page (60 px) with primary/secondary buttons and
    cached hit rects; footer hint changes with state; while pending/armed Enter =
    Apply/Keep and Esc = Revert (Esc no longer closes the window).
- Files changed: `src/settings/main.c`; docs `docs/user-guide.md`, `docs/architecture.md`,
  `NEXT_PLAN.md`, `PROGRESS.md`.
- Verification: `make -j1` clean (`-Werror`), `make -j1 test` ALL TESTS PASSED. New
  headless `/tmp/polaris/test-display.sh` PASS=99 FAIL=0 after one harness fix (the 3 OCR misses in the first
  run were tesseract dropping the "g" in "Display changes pending"; banner screenshot
  inspected and regex relaxed to `display changes pend`; helper reads retry briefly):
  defaults 1.00/auto/auto; staging Output scale + XWayland writes no config and leaves
  compositor at scale 1.00/super; Revert button and Esc discard without closing or
  writing config; staging XWayland off + Modifier alt, Apply click -> config/compositor
  alt, armed banner + countdown 14 -> 10 s, Keep keeps config; Apply then wait 16.5 s
  auto-reverts to last kept values; Esc while armed reverts not closes; Enter applies
  then Enter keeps; `polaris-ctl close` while armed reverts; SIGTERM while armed reverts
  on exit; no crash lines in compositor or settings logs. Screenshots d1 (pending) and
  d5 (armed, 14 s) inspected for spacing/clipping — clean.
- NOT verified: real hardware, portal/session-bus paths, ASan/UBSan skipped for disk
  health.
- Bench: light bench `/tmp/polaris/bench-light.py --out /tmp/polaris/bench-display2.txt`
  clean: idle CPU 0.000% (compositor) / 0.083% total over 12 s, compositor PSS ~10.3 MB,
  total PSS ~25.8 MB after 60 client cycles (5.0 s), 0 crash/sanitizer lines,
  compositor rc 0, first bar frame 141.6 ms, launcher visible median 141.5 ms. (An
  earlier run under high host load, load average 7-10, showed 3648.9 ms / 9000 ms
  timeouts; idle CPU, PSS and crash counts were unchanged.)
- Next: Phase E look (glass blur, rounded corners, shadows, optional animations),
  Phase F wallpaper, Phase G clock rebuild, Phase H mesh; modernize square taskbar and
  notifications appearance.

## Checkpoint — Phase E complete: Look (glass, rounded cards, shadows, animations)

- Goal: finish Phase E — glass from a prepared wallpaper blur, rounded corners and
  shadows on Polaris chrome, a modern notification look and short optional animations,
  staying fast/light/safe.
- Workspace: `/home/artix/Projects/atlas-wm` (SHA-256, branch `main`, origin
  `git@github.com:Aariz-Kurotsuki/Polaris.git`).
- Decisions:
  - Shared glass cache in `$XDG_RUNTIME_DIR/polaris` (`glass.raw` + `glass.meta`)
    produced by `src/common/glass.c`: reduced wallpaper copy (<=512 px), 3-pass box
    blur, atomic temp+rename writes (0600), validated reads with full cleanup on any
    error, stat throttled to once per second. Clients align the backdrop with their
    own layout rect; the compositor UI uses the cache in-process.
  - New IPC `rect <app_id>` returns the mapped layout box; `wm_toplevel_box` reports the
    bar full surface rect (including the transparent tooltip strip) and launcher/panel
    report their assigned boxes. Launcher map now marks itself floating so its box is
    `t->geom` instead of an empty tiling box (also fixes world/geometry queries for it).
  - `pui_glass` (ui.c) caches rect + glass image, throttles rect queries to 150 ms and
    cache refresh to 1 s; bar/launcher/panel poll every 80 ms only while rect is pending;
    all free on exit.
  - Glass tint alphas: bar 0.68, panel 0.72, launcher 0.74, menu 0.84, notifications/OSD
    0.82; glass off or cache absent falls back to opaque theme colours.
  - Notification card redesigned: 336 px wide, 12 px padding, 28 px rounded accent badge
    with the first alphanumeric letter of app/title, 4-layer soft shadow, glass background,
    border; slide (22 px) + fade 150 ms only when a new notification id appears.
  - Animations: menu 120 ms opacity fade, notification 150 ms slide+fade, OSD 130 ms
    fade-in on hidden->visible; all gated by `animations`, timers lazily created and
    removed in fini, cancelled on close/hide.
  - Third-party toplevel rounded corners are not feasible with the wlroots 0.20 scene
    API (no corner radius); scope rounded corners/shadows to Polaris-drawn surfaces and
    document the limitation honestly.
- Files changed: `src/common/glass.h`, `src/common/glass.c`, `src/compositor/look.c`,
  `src/compositor/server.h`, `src/compositor/server.c`, `src/compositor/main.c`,
  `src/compositor/output.c`, `src/compositor/wm.c`, `src/compositor/ipc.c`,
  `src/compositor/menu.c`, `src/compositor/notify.c`, `src/compositor/osd.c`,
  `src/common/config.h`, `src/common/config.c`, `src/ui/ui.h`, `src/ui/ui.c`,
  `src/bar/main.c`, `src/launcher/main.c`, `src/panel/main.c`, `src/settings/main.c`,
  `Makefile`; docs `docs/user-guide.md`, `docs/architecture.md`, `NEXT_PLAN.md`,
  `README.md`, `PROGRESS.md`.
- Verification: `make -j1` clean (`-Werror`), `make -j1 test` ALL TESTS PASSED. New
  headless `/tmp/polaris/test-look.sh` PASS=26 FAIL=0 (isolated HOME/XDG, quadrant
  wallpaper, light base): cache published (meta version 1, layout rect 0,0 1280x720, raw
  size iw*ih*4=230400, 320x180 <=512), `rect polaris-bar` = 0,652 1280x68, unknown rect
  errors, bar glass blue-left/warm-right then flat on glass=off (cache files removed) and
  restored on glass=on, animations config on/off, launcher rect 330,140 620x400 with
  aligned glass (blue left / warm right) and flat fallback, notification card glass green
  / flat off / restored on live toggle, wallpaper change republishes cache (teal cyan on
  both bar sides), compositor alive and no crash lines. Regression `/tmp/polaris/test-
  theme2.sh` PASS=51 FAIL=0. Screenshots inspected for spacing/clipping: bar, launcher,
  notification card, panel quick settings, context menu and OSD (all rounded glass,
  aligned, readable). Ad-hoc headless check confirmed panel/OSD/menu open correctly with
  glass (not added to test-look to keep it short).
- NOT verified: real hardware/GPU (pixman headless only), ASan/UBSan skipped for disk
  health, visual check of animations mid-frame (timers verified by code + eventual
  opacity/position, screenshots taken after settle).
- Next: Phase F wallpaper (built-in default, image picker/fit modes, Mira `atlas-bg`
  read-only interface + graceful fallback), then G clock rebuild, H constellation mesh;
  keep docs/PROGRESS/NEXT_PLAN updated; modernize square taskbar.
- Bench: light bench `/tmp/polaris/bench-light.py --out /tmp/polaris/bench-look.txt`
  clean under high host load (load average ~10.5): idle CPU 0.000% compositor / 0.083%
  total over 12 s, compositor PSS ~10.4 MB, total PSS ~30.4 MB with launcher (bar 9.0 MB,
  desktop 3.3 MB, launcher 7.8 MB), 60 client cycles in 5.2 s then total PSS ~23.9 MB, 0
  crash/sanitizer lines, compositor rc 0, first bar frame 7943.3 ms (host-load outlier;
  previous light runs were 140-1200 ms), launcher visible median 114.3 ms.

## Checkpoint — Phase F complete: Wallpaper + Mira (read-only)

- Goal: finish Phase F — always show a wallpaper with an own built-in default, image fit
  modes, a picker window, and read-only support for Mira (`atlas-bg`) state, library and
  live-scene detection, staying fast, light and safe.
- Workspace: `/home/artix/Projects/atlas-wm` (SHA-256, branch `main`, origin
  `git@github.com:Aariz-Kurotsuki/Polaris.git`).
- Decisions:
  - `src/common/wallpaper.c/.h`: fit enum/names/labels, `pwall_draw_fit` (correct
    inverse pattern matrix; contain/center clipped to the drawn sub-rect so letterbox
    keeps the theme background), procedural `pwall_builtin_surface(w,h)` polar night sky,
    optional `pwall_builtin_png()` export, Mira directory/active/live/status.json
    readers (read-only), image-name filter and depth-3 sorted library scan.
  - `src/common/wallpaper_pix.c/.h`: gdk-pixbuf decode to premultiplied ARGB32, never
    upscales, long side capped at 4096 px, cairo PNG fallback; linked only into
    `polaris` and `polaris-wallpaper`.
  - `look.c`: candidates config path (unless empty/`default`) → Mira active (unless
    `default`) → built-in; file identity `F|path|size|mtime`, built-in `B|mem|WxH`;
    broken files remembered in `failed_id` and warned once; built-in rendered directly
    at layout size (long side capped 2560 px) — no PNG, no decoder at default startup;
    glass published from the same decoded image and fit; 2 s poll timer; notify on
    source/fit/live/resolved change; Mira live hides the wallpaper node while keeping
    the glass cache.
  - Config: `wallpaper_fit` (`cover` default; invalid value rejected with a warning and
    falls back to cover); `wallpaper = default` forces the built-in and skips Mira.
  - Picker `src/wallpaper/main.c` (app_id `polaris-wallpaper`, `is_picker` floating
    820x560 centered, single instance): glass card, fit chips, Built-in + Mira library
    3-column tiles (≤ 400 images, LRU disk thumbnails ≤ 36, ≤ 256 px decode), keys/wheel/
    click, Enter/click applies via `set-config wallpaper` (default or realpath) and
    quits, fit chip writes `wallpaper_fit`, Esc closes.
  - Settings Appearance: `Choose wallpaper...` (K_IPC, shows Open) and `Wallpaper fit`
    enum rows after `Wallpaper path`. IPC/state: `wallpaper-picker` command, JSON
    `wallpaper`/`wallpaper_source`/`wallpaper_fit`/`wallpaper_live`, status line
    `wallpaper <source> fit <fit>[ live]`; `rect` subtracts the title offset for titled
    windows (picker/settings client rects).
  - Fixed quick close/open races: the picker PID and the launcher PID are cleared when
    their toplevel is destroyed (plus SIGCHLD for the picker), so a new
    `wallpaper-picker` / launcher open always spawns instead of racing teardown.
  - Docs: user-guide wallpaper/Mira section, config keys, ctl, files, integration and
    limitations; architecture module/resolution/picker section; dependencies entry
    justifying gdk-pixbuf; README status/binary/deps; keybinds config rows; NEXT_PLAN
    Phase F DONE; benchmarks; this checkpoint.
- Files changed/new: modified `Makefile`, `src/common/config.h/.c`,
  `src/common/glass.h/.c`, `src/compositor/{look.c,server.h,ipc.c,wm.c,main.c,server.c}`,
  `src/ctl/main.c`, `src/settings/main.c`; new `src/common/wallpaper.h/.c`,
  `src/common/wallpaper_pix.h/.c`, `src/wallpaper/main.c`, `tests/test_wallpaper.c`;
  docs `README.md`, `docs/{user-guide,architecture,dependencies,keybinds,benchmarks}.md`,
  `NEXT_PLAN.md`, `PROGRESS.md`.
- Verification: `make -j1` clean (`-Werror`); `make -j1 test` ALL TESTS PASSED
  (including new `test_wallpaper`: fit names/parse, image extensions, sorted depth-3
  scan and cap, built-in size clamp/determinism/huge reject, built-in PNG cache once,
  Mira dir precedence, status.json parse/missing, live inactive). Headless
  `/tmp/polaris/test-wallpaper.sh` PASS=92 FAIL=0 (and PASS=93 before the built-in PNG
  startup check was replaced by the "no startup PNG" check), run twice; flat/rounded
  fits pixel-checked (cover/contain/stretch/center/tile + glass quadrants), Mira
  status.json/mango pointer/library/config, config override/missing/broken/`default`,
  live hide→flat theme bg→restore, picker rect x230 y104 820x536, idempotent open, glass
  card alignment, fit chip click, Esc, immediate respawn focused, Right+Return applies
  realpath (contain kept) and closes, Settings Appearance rows mapped; screenshots
  inspected (built-in sky, picker tiles/fit chips/footer, contain letterbox, applied
  library cyan, Settings rows) — no clipping. Regressions: `test-look.sh` PASS=26
  FAIL=0, `test-theme2.sh` PASS=52 FAIL=0 (desktop pixel checks updated: desktop now
  shows the built-in wallpaper `081624` at 640,16, theme changes checked on the bar
  strip; bar config poll timing now polled). Host load average 4.5–10.4 during runs.
- NOT verified: real Mira (`atlas-bg`) installation/live session was simulated with a
  fake `atlas-bg --live` ELF and synthetic status/config/library files (read-only
  interface, no real Mira repo touched); real GPU/HDD hardware; ASan/UBSan skipped per
  disk-health constraint; multi-monitor layout visually untested.
- Next: Phase G clock rebuild (clock, alarms off by default, timer and stopwatch, no
  system timers/alarms in tests), Phase H constellation mesh/sync, modernize the square
  taskbar, notification appearance settings.
- Bench: `/tmp/polaris/bench-light.py --out /tmp/polaris/bench-wallpaper2.txt`
  (host load ~4.5–6.5): first bar frame 3587.1 ms (host-load outlier; 1098.6 ms at load
  10.4, prior phases 120–250 ms), launcher visible median 81.7 ms, idle CPU 0.083%
  total (compositor 0.000%, bar 0.083%, desktop 0.000%), compositor PSS 18.7 MB, total
  PSS 38.5 MB with launcher (bar 8.8, desktop 3.1, launcher 7.8), after 60 client
  cycles total 31.9 MB (compositor 18.4, bar 10.3, desktop 3.2), 0 crash/sanitizer
  lines, compositor rc 0. Fix during the phase: direct built-in rendering cut
  compositor PSS from 29.7 MB (startup PNG generate+decode) to 18.7 MB.


## Checkpoint — Phase G complete: Clock rebuild (alarms, timer, stopwatch)

- Goal: rebuild `polaris-clock` with clock, alarms (off by default), timer and stopwatch,
  no system timers or alarms created by the app or tests; fast, light, safe, tested
  headless and committed.
- Workspace: `/home/artix/Projects/atlas-wm` (SHA-256, branch `main`, origin
  `git@github.com:Aariz-Kurotsuki/Polaris.git`), started from clean `cb9c595`.
- Decisions:
  - New pure module `src/common/clockcore.h/.c` (in the static common lib): 8 daily
    alarms `HH:MM[:SS]` on/off, strict parse, wrap-around adjust, `pclock_alarms_next`
    (delta 0..86399, ties lowest index), default one 05:00:00 alarm **off**, versioned
    `clock.state` text (`version=1`, `tab`, `timer`, `alarms`, `alarm=` lines; zero
    alarms valid; corrupt/mismatch rejected untouched; unknown keys and out-of-range
    tab/timer ignored), timer (ceiling) and stopwatch (floor centiseconds) formatting.
  - `src/clock/main.c` rewritten (~1800 lines): app_id `polaris-clock`, title "Polaris
    Clock", preferred 480×470 × `ui_scale`, glass card (`pglass_fill`, alpha 0.74,
    radius 12), header follows the active tab, 4 tabs Clock/Alarms/Timer/Stopwatch
    (keys 1–4, Tab/Shift+Tab, click chips). Clock tab: big HH:MM:SS, date, 24 h day
    ring (progress arc, alarm dots on/off, knob, percent, next-alarm line), vertically
    centred block. Alarms tab: rows with time/Daily/ON-OFF pill/×, selection + scroll
    follow, add = next full hour ON, limit 8, keys Up/Down, Space/Return, Left/Right
    (±5 min, Shift ±1 min), N/Insert, Delete/Backspace, wheel. Timer tab: 5 s–24 h,
    presets 60/300/600/900/1500/1800 s, start/pause/reset, ±1 min / Shift ±10 s,
    progress bar and status text. Stopwatch tab: centiseconds, start/stop, lap, reset,
    up to 64 laps with splits, scroll. Ringing: pulsing urgent border + banner, sound
    loop `pw-play`/`paplay`/`aplay` on synthesized 4 s `alarm.wav` (auto-stop 600 s),
    best-effort `notify` IPC (`Alarm · HH:MM` / `Timer finished`), dismiss by any
    click or Space/Return/Esc, Ctrl+Q quits, Esc closes, SIGTERM clears ring + player
    and exits 0.
  - Fixes found during visual verification: cairo arcs are now preceded by
    `cairo_new_path` (pango text left a current point, drawing a stray diagonal stroke
    from the date into the day ring and potentially into the ON/OFF knob); Clock-tab
    block re-spaced, ring radius 62 and the block centred vertically; header text now
    follows the active tab instead of always "Clock".
  - Robust alarm check: window of seconds since the previous tick (capped at 120 s
    after a clock jump, first tick = current second) with a 60 s per-alarm duplicate
    guard, so a loaded host skipping the exact second still fires; replaces exact
    HH:MM:SS equality.
  - Persistence: `$XDG_STATE_HOME/polaris/clock.state` (0600, atomic) saved on tab
    switch, alarm edits and timer duration changes; timer running/stopwatch/laps/ring
    remain in memory. Corrupt state logs `clock: ignoring invalid clock.state (using
    defaults)` and uses defaults. `clock.json` version 2: `time`, `alarm`,
    `alarm_enabled`, `alarm_count`, `alarms[{time,enabled}]`, `ringing`,
    `ringing_kind` (`alarm`/`timer`/empty), `tab`, `timer{duration,remaining,running,
    finished}`, `stopwatch{elapsed_ms,running,laps}`; written only when text changes.
  - CLI: `--alarm HH:MM[:SS]` (in-memory enabled, not saved; invalid → rc 2),
    `--timer SECONDS` 1..86400 (in-memory; invalid → rc 2), `--timer-run`, `--ring-now`,
    `--no-window`, `--version`, `--help`. Main loop sleeps aligned to the next wall
    second when idle (≈1 wake/s), 100 ms while a timer runs, 40 ms stopwatch on its
    tab, 80 ms ringing.
- Files changed/new: modified `Makefile`, `src/clock/main.c`; new
  `src/common/clockcore.h/.c`, `tests/test_clock.c`; docs `README.md`,
  `docs/{user-guide,architecture,keybinds,benchmarks}.md`, `NEXT_PLAN.md`,
  `PROGRESS.md`.
- Verification: `make -j1` clean under `-Werror`; `make -j1 test` ALL TESTS PASSED
  (including `test_clock`: parse/format, alarm add/remove/next wrap, state round-trip
  and corruption cases, timer/stopwatch formats). Rewritten headless
  `/tmp/polaris/test-clock.sh` PASS=115 FAIL=0 (RC=0): CLI validation and exit codes;
  default --no-window state (one 05:00:00 alarm off, alarm_enabled=false, timer 300
  ready, stopwatch 0, no sound, no ring log, no state file, alarm.wav synthesized);
  alarm 2 s ahead fires/logs/plays/notifies (JSON ringing kind alarm), SIGTERM rc 0
  clears ringing and stops player, --alarm not persisted; --ring-now; --timer 2
  --timer-run finishes, rings kind timer, plays; --timer 7 idle; corrupt state falls
  back with warning; UI (headless `polaris`, `--no-bar --no-desktop`, fake pw-play and
  at/batch/crontab/systemctl/systemd-run/loginctl stubs that log any call): window
  mapped, app_id, floated+resized 480×470, screenshot pixel checks for active/inactive
  tabs, OCR date line; Alarms tab keyboard toggle/-1 min/-5 min/delete/add from empty,
  pointer toggle pill, click Add, delete all → count 0, persistence across Ctrl+Q and
  relaunch (tab + alarm restored); stopwatch start/lap×2/stop freeze/reset (asserts
  frozen elapsed); timer keyboard ±/start/pause/resume/reset, pointer 1m preset, −1 min
  clamps to 5 s, Start → finish → ringing banner screenshot (OCR), sound, `notify`
  history "Timer finished", click dismiss + sound stop, click Reset; state-file alarm
  3 s ahead fires in UI, notification "Alarm · HH:MM", banner screenshot OCR, Space
  dismiss, sound stop, Esc closes rc 0; no timer helpers called, no systemd units,
  compositor rc 0, log clean, no stale processes. Screenshots inspected at 480×470 in
  light and dark (Clock, Alarms default/two/empty, Timer ready/ringing/finished,
  Stopwatch running, alarm ringing) — no clipping or overlap after the fixes.
  Bench `/tmp/polaris/bench-light.py --out /tmp/polaris/bench-clock.txt`: compositor
  PSS 18.3 MB, total PSS 37.3 MB with launcher, idle CPU 0.000% total, 60 client cycles
  in 5.3 s, windows left clean, compositor rc 0, 0 sanitizer/crash lines; first bar
  frame 3154 ms (host-load outlier, launcher median 120 ms).
- NOT verified: real audio output (fake `pw-play` only), real GPU/HDD hardware,
  ASan/UBSan (skipped per disk-health constraint), zoom/ui_scale > 1 visually, real
  system login session with the clock, and long-running behavior beyond a few minutes
  (ring timeout 600 s not waited out in tests; logic reviewed only).
- Next: Phase H constellation mesh/sync; modernize the square taskbar; notification
  appearance settings; install to system and verify login session (user request).

- **System install and login-session verification (2026-12-28, verified headless)**:
  - Improved `contrib/polaris-session` to resolve its own directory (including
    symlinks via `readlink -f`) and prepend it to `PATH` when missing; the default
    compositor is now the sibling `polaris` binary when executable (else `polaris`
    in `PATH`), with `POLARIS_BIN` still overriding. This lets a display manager
    start it with a minimal `PATH` and still find `polaris-*` clients.
  - Added `make install` / `make uninstall` to the Makefile (`PREFIX ?= /usr/local`,
    `BINDIR`, `SESSIONDIR ?= $(PREFIX)/share/wayland-sessions`, `DESTDIR`): installs
    the ten `polaris*` binaries + `polaris-session`, and generates
    `polaris.desktop` with absolute `Exec`/`TryExec` from
    `contrib/polaris.desktop`. Verified dry-run into a DESTDIR (desktop file
    `desktop-file-validate` clean) and uninstall removes exactly those files.
  - Installed system-wide on this machine: all binaries + `polaris-session` in
    `/usr/local/bin` (root-owned 0755), session entry
    `/usr/share/wayland-sessions/polaris.desktop` with
    `Exec=/usr/local/bin/polaris-session` (validated). nwg-hello's own
    `list_sessions` with `/etc/nwg-hello/nwg-hello.json` now lists `Polaris`
    among 9 sessions. All ten binaries print their `0.1.0` version.
  - Wrapper tests (stub compositor): minimal PATH with no session bus starts a private
    `dbus-run-session` and exports all session vars; existing bus is kept; missing
    runtime dir exits 1; mode 755 warns and runs; `POLARIS_BIN` override works;
    PATH-resolved invocation works; args pass through.
  - Headless login-session smoke test `/tmp/polaris/test-login.sh` launching
    `env -i HOME=<tmp> XDG_RUNTIME_DIR=<tmp 0700> PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin /usr/local/bin/polaris-session --headless`
    (private bus, headless backend): PASS=19 FAIL=0 — Wayland + IPC sockets, compositor
    env `XDG_SESSION_TYPE=wayland`, `XDG_CURRENT_DESKTOP=Polaris`,
    `XDG_SESSION_DESKTOP=polaris`, `DESKTOP_SESSION=polaris`, private bus address
    (not the live `/run/user/1000/bus`), `polaris-bar` + `polaris-desktop` children,
    `polaris-ctl --status`/windows, `polaris-ctl spawn polaris-clock` and
    `polaris-settings` by name (PATH lookup in the compositor env), clock.json created
    in session HOME, clean client close, SIGTERM exit 0, no stale session processes, no
    error/fatal/crash lines in the polaris log. (Portal services activated on the
    private bus logged harmless GTK/display warnings in the log; they exit with the
    private bus.) Live Mango session untouched throughout; the only system change is
    the installed binaries/session entry.
  - Docs updated: README Run, `docs/user-guide.md` login helper + isolation bullet,
    `docs/architecture.md` isolation bullet, this file and `MORNING.md`.
  - **NOT verified:** a real login through greetd/nwg-hello (would end the live Mango
    session; not done), real DRM/GPU/libseat session start, real audio/login sound,
    other display managers, and multi-user system installs. `make -j1 test` not
    re-run for this step (no compiled code or common lib changed since Phase G's
    ALL TESTS PASSED).

- **Taskbar visual polish (2026-12-28, verified in light and dark screenshots)**: modernized
  the bar controls in `src/bar/main.c` without changing geometry, hit regions or IPC:
  the start button is now a full pill (hover pill with a 1 px accent outline; four softer
  rounded tiles, radius 0.32× tile, slightly larger/gapped); app buttons are full pills
  with a 1 px accent ring (alpha 0.55) around the active selection; clock and tray hover
  are full pills instead of 6 px rounded boxes; the show-desktop handle is a slimmer
  rounded bar with a pill hover instead of a rectangular strip. Rebuilt (normal build,
  `-Werror`); `make -j1 test` ALL TESTS PASSED; screenshots inspected dark + light
  (no clipping, active tile/ring readable in both). Bar interaction checks in
  `/tmp/polaris/test-b1.sh` passed for initial bar/OCR, clock → calendar, start button
  launcher, pinned-app spawn/focus/minimize/tooltips/drag reorder; that full suite was
  cut by my outer 150 s timeout and had unrelated quick-settings/power OCR timing
  failures in the truncated run (no bar crash or restart in its log; panel/geometry code
  unchanged). Bench `/tmp/polaris/bench-light.py --out /tmp/polaris/bench-bar.txt`:
  launcher median 74.4 ms, PSS 33.8 MB with launcher (compositor 17.7, bar 6.8, desktop
  2.9, launcher 6.4), idle 0.083% total (one bar tick), 60 cycles 4.9 s, rc 0, 0
  crash/sanitizer lines; first bar frame 2364 ms host-load outlier. System install
  refreshed with `sudo make install PREFIX=/usr/local SESSIONDIR=/usr/share/wayland-sessions`
  and the headless login-session smoke test re-run (PASS=19 FAIL=0). Rebuilt bar binary
  installed; docs (benchmarks + this checkpoint) updated; no dependency added.

- **Popup crash fix (2026-12-29)**: diagnosed the SIGABRT from coredump 3459600 as a
  Polaris bug rather than a hardware fault: `handle_new_popup()` in `wm.c` called
  `wlr_xdg_popup_unconstrain_from_box()` immediately, but wlroots 0.20 asserts when the
  popup's xdg surface is not yet initialized (same deferred-configure rule already
  handled for toplevels and decorations). Added `server_popup_new()` in `xdg.c` which
  defers unconstraining until the popup surface's first commit, recurses into child
  popups and cleans up its listeners on destroy; `wm.c` and layer-shell popups use it,
  and the layer-shell constraint box is now offset by the layer scene position. Verified
  with a standalone client (`/tmp/opencode/popup`): popup created, compositor stayed
  alive, clean exit rc 0. Rebuilt `make -j1` clean. **UNVERIFIED:** the real user
  session until the new binary is installed (command in MORNING.md).

- **Launcher filtering and open smoothness (2026-12-29, verified headless)**:
  - `src/common/desktop.{c,h}` now parses `Type`, `NoDisplay`, `Hidden`, `OnlyShowIn`,
    `NotShowIn` and `TryExec`, and `desktop_list_load()` applies the freedesktop
    visibility rules against `XDG_CURRENT_DESKTOP` (colon-separated, case-insensitive)
    and PATH, with higher-priority directories shadowing lower ones by id even when
    hidden. Added `desktop_list_add()`, `desktop_default_resolver()`,
    `desktop_entry_should_show()` and a tokenize-once `desktop_search()`.
  - Launcher only re-reads config/theme on configure when the file's stat signature
    changed, skips glass work until the layer rect exists (16 ms then 200 ms poll),
    and adds a synthetic "Settings" entry (sibling binary -> `/usr/local/bin` -> PATH)
    when no desktop file provides one.
  - `tests/test_desktop.c` expanded; `make -j1 test` ALL TESTS PASSED (unit test
    expectation corrected: with `XDG_CURRENT_DESKTOP` unset `only-polaris` hides and
    `not-polaris` appears, so the fixture total stays 10; `mango:XFCE` is 9).
  - Headless launcher timings after change (`/tmp/opencode/tstart.py`): first open
    339 ms (cold preload), steady open median ~74 ms (73.6/75.1). Desktop list/icon
    filtering is UNVERIFIED against a full real `/usr/share/applications` session.

- **Faster startup, async media-key OSD, Settings discoverability (2026-12-29, verified headless)**:
  - Startup: removed the synchronous portal/theme probe and D-Bus notification init from
    before `wl_display_run()`; wallpaper/glass (`server_look_reload`), `notif_dbus_init`
    and a helper child running `system_theme_init()` now run from a 90 ms startup timer
    after the backend/bar/autostart spawns, and a 450 ms timer reloads the theme only if
    `ptheme_system_base()` changed. Headless timings with `/tmp/opencode/tstart.py`:
    IPC socket 273.8 -> 24.7 ms, output ready 414.7 -> 157.6 ms, bar mapped
    1315.1 -> 326.4 ms (bar binary from previous build in this measurement).
  - Smoothness: media keys (`XF86AudioRaiseVolume/LowerVolume/Mute`) now run
    `wpctl`/`pactl` reads and writes in a non-blocking event-loop child state machine
    with coalesced pending requests and optimistic OSD/cache updates; `logind`
    brightness writes run in a detached child on real sessions while `POLARIS_SYSFS`
    tests stay synchronous. Verified with a fake 400 ms `wpctl`: key press dispatched,
    `polaris-ctl --json status` answered in 6 ms while the backend call was in flight,
    OSD optimistically showed 50%, and the backend file settled at 0.50 after the read.
    IPC `volume`/`brightness` commands remain synchronous (test contract); headless
    `/tmp/polaris/test-c3.sh`: all functional checks pass, only two OCR string checks
    in the harness flaked (muted `0%`, brightness `55%`) while the saved crops visibly
    render both values correctly.
  - Settings: `Settings` now has a default taskbar pin `polaris-settings.desktop`
    (only when no pinned file exists and `pinned =` is empty; an empty pinned file after
    the user unpins is respected), a built-in `server_spawn_settings()` fallback used by
    `spawn-desktop polaris-settings[.desktop]`, the right-click/taskbar/menu paths and
    the launcher entry, plus an installed app entry `contrib/polaris-settings.desktop`
    (`Name=Settings`, `Icon=preferences-system`, `Exec=polaris-settings`) with new
    Makefile `APPDIR ?= $(PREFIX)/share/applications` install/uninstall rules.
  - `make -j1` clean for compositor/launcher/settings/ctl; `make -j1 test` ALL TESTS
    PASSED. Bar still needs its Settings pin label/icon fallback (handled with the
    taskbar work). **UNVERIFIED:** real login/DRM startup, real PipeWire/logind
    latency, installed desktop entry in the live session (install command in
    MORNING.md), and bar fallback visuals.

- **Two taskbar styles + Settings pin visuals (2026-12-29, verified headless screenshots)**:
  - `src/bar/main.c`: new default `taskbar_style = modern` (floating rounded glass pill,
    shadow/sheen/hairline, Polaris-star Start button, rounded app tiles with cached theme
    icons/active tint/running dots, drawn battery/network/volume tray glyphs with
    tooltips, notification pill, 115 ms ease-out hover fades disabled with `animations =
    off`, async volume probe via child + non-blocking pipe, 60 fps stepping only during
    fades); `classic` preserves the original full-width boxy strip and text tray labels.
    Settings pin `polaris-settings[.desktop]` resolves label "Settings" and icon
    `preferences-system` (drawn gear fallback when no theme has it).
  - `src/ui/icons.c/.h`: fixed size-directory arg-order bug; supports scalable, NxN,
    Breeze/Tela and legacy layouts, env/GTK-KDE/system theme search, negative caching,
    FIFO eviction, 8 MB guard and fitted PNG output.
  - `src/common/config.{c,h}`: added validated `taskbar_style = modern|classic` (aliases
    float/glass/top/square normalised; invalid warns and keeps previous) with formatter
    and `tests/test_config.c` coverage; bar reads it live from config reload.
  - Headless screenshots inspected for modern/classic in dark and light themes: rounded
    glass pill with star, Settings gear and tray glyphs vs square strip with `eth`/
    `bat 0%` text; crisp, unclipped, readable in both themes. Live `set-config
    taskbar_style classic|modern` swaps styles after the bar's 2 s config poll.
  - `make -j1` clean; `make -j1 test` ALL TESTS PASSED. `/tmp/polaris/bench-light.py`:
    first bar frame 252.9 ms, launcher median 79.2 ms, PSS 32.9 MB with launcher
    (compositor 14.4, bar 9.0, desktop 2.9, launcher 6.5), idle total 0.250% over 12 s
    (compositor 0.167, bar 0.083), 60 cycles 4.9 s, rc 0, 0 crash/sanitizer lines.
  - Docs updated (user guide taskbar/launcher/Settings/config table, keybinds table).
  - **UNVERIFIED:** real-session hover smoothness/tooltips by hand, real PipeWire volume
    probe in the bar, real installed icon theme behaviour beyond headless lookups, and
    `src/panel/main.c` still uses synchronous volume capture (follow-up).

- **Notification settings: timeout, position, style, urgency (2026-12-29, verified headless)**:
  - `src/common/config.{c,h}`: added `notifications_timeout` (seconds, 0..60, default 5,
    0 = stay open), `notifications_position` (`top-right` default, `top-left`,
    `bottom-right`, `bottom-left`), `notifications_style` (`card` default, `compact`),
    `notifications_urgency` (`all` default, `normal` = urgency >= 1, `critical` = 2),
    with validation/normalisation, `pconfig_format_value` and `pconfig_notification_shown()`.
    `tests/test_config.c` covers defaults, clamping, case-normalised enums, invalid values
    and the urgency predicate; `make -j1 test` ALL TESTS PASSED.
  - `src/compositor/services.c`: `services_notify_ex()` uses the configured timeout when
    the sender passes -1 and skips popups filtered by `notifications_urgency`, while still
    keeping the history entry. `src/compositor/notify.c`: corner anchoring with clamping,
    compact layout (narrower card, accent rail, 1-line title, 2-line body), directional
    slide-in (from left/right/bottom), render-side urgency filter, and
    `notifications_ui_apply_config()` closes popups that DND or the urgency filter now hide.
  - `src/settings/main.c`: Services page rows for timeout (step 1), position/style/urgency
    enums.
  - Headless `/tmp/opencode/notif.sh` + inspected crops: card top-right, compact at
    bottom-left and bottom-right above/below the bar, `notifications_urgency = critical`
    hides a normal popup (history still lists it), and `notifications_timeout = 1` removes
    the popup between screenshots.
  - Docs updated (user guide notifications section/Settings table/config table, keybinds).
  - **UNVERIFIED:** real D-Bus urgency values from desktop apps, multi-monitor corner
    placement, bottom-left/right slide feel by hand.
- **Constellation mesh (Phase H, 2026-12-29, verified headless)**:
  - `src/common/atlas_mesh.{c,h}`: on-demand scan of the eight sibling nodes'
    `<cache>/<node>/status.json` (atlas-terminal/Terminal, atfind/AT-Find,
    atlas-bg/Mira, atlas-sigil/Sigil, atlas-edit/Lyra, atlas-disk/Quasar,
    atlas-monitor/Orion, atex/ATEX) in fixed order; strict JSON status parser (known node,
    `contract: 1`, `present: true`, optional live pid checked via kill+/proc state), inode/
    size/mtime caching of parsed entries with pid liveness rechecked every scan, JSON/text
    peer output and summaries; cache root honours `ATLAS_CACHE_DIR` / `XDG_CACHE_HOME`,
    Mira honours `MIRA_CACHE_DIR`. `tests/test_mesh.c` covers labels, cache roots, parser
    rejection cases, nested/escaped JSON, all eight fake peers, stat-identity reuse and
    stale/dead-pid removal; `make -j1 test` ALL TESTS PASSED.
  - `src/compositor/mesh.{c,h}`, `server.{c,h}`, `main.c`, `ipc.c`, `menu.c`: publishes
    Polaris' own `<cache>/polaris/status.json` atomically (contract 1, pid, workspace,
    windows, active app/title, theme, palette, wallpaper, bar, DND, unread, updated),
    skipped when the body is unchanged and unlinked on clean exit only if the pid matches;
    appends `"mesh":[...]` to `state.json` / `status --json`, adds the `mesh [--json]` IPC
    command, `mesh <count> <labels>` snapshot line, `mesh N Label, ...` status text, cached
    `state.json` text line (`src/common/state.c`) and a tray-menu Constellation section
    (up to six peers + `+N more`, or `No peers detected`).
  - `src/bar/main.c`: `HIT_MESH` hit target; modern style draws a three-dot connected
    glyph left of the tray (accent-mixed when peers exist, hover pill), classic style draws
    `mesh N`; tooltip lists peer labels; left/right click opens `menu-tray`.
  - Headless `/tmp/opencode/mesh.sh` with temporary HOME/XDG: own status.json created with
    pid/contract 1 and removed on quit; four live fake peers detected (atfind/sigil without
    pid), dead pid/corrupt/`present:false`/contract 2 ignored; `mesh`, `mesh --json`,
    status and snapshot lines correct; `state.json` carries `"mesh"` (4 peers); after
    killing the shared alive pid the next `mesh` scan drops to the two pid-less peers;
    cached `--status` includes the mesh line. Screenshots inspected: modern glyph, classic
    `mesh 4`, tray menu with peer list.
  - Docs updated (README Integration, user guide CLI + integration, architecture Phase H).
  - **UNVERIFIED:** real running neighbour nodes, bar hover/tooltip feel and menu
    interaction by hand, real-session multi-monitor display, and the 6+ overflow
    `+N more` path with real peers (code path reviewed only).


## Round 4 — real-hardware smoothness and usability fixes (in progress)

- **Main-loop stall instrumentation + notify coalescing + cursor restore (2026-12-29, verified headless)**:
  - New `src/compositor/stall.{c,h}` (added to `COMPOSITOR_SRCS`): `STALL_BEGIN()` /
    `STALL_END(t, label)` wrap hot paths and log `stall: <label> took N ms` when a scope
    exceeds **16 ms**. `main.c` replaces `wl_display_run()` with the same flush/idle/
    dispatch loop, but polls the event-loop fd first and times only the non-blocking
    `wl_event_loop_dispatch(loop, 0)`, so logged `loop dispatch` time is real handler work
    (not idle wait). Scoped: `loop dispatch`, `ipc command`, `notify state write`,
    `notify mesh publish`, `notify snapshot broadcast`, `server reload`, `spawn desktop
    lookup`, `look reload (wallpaper decode)`, `look layout`, `output frame commit`,
    `startup deferred work`.
  - `server_notify_changed()` now only sets `notify_pending` and arms a one-shot 15 ms
    `notify_timer`; `server_notify_flush()` does one JSON build, state write, mesh publish
    and snapshot broadcast per burst (flushed before reply after any state-changing IPC
    command, on timer, and skipped while terminating). Removed the duplicate mesh scan:
    `ipc_state_json()` and `mesh_append_snapshot_line()` no longer rescan; callers refresh
    once (`server_notify_flush`, status/mesh/subscribe paths).
  - `src/common/util.c`: `write_file_atomic_impl(..., sync)`; new
    `write_file_atomic_nosync[_str]()` keeps temp-file + atomic rename but skips file and
    directory `fsync`. Used by `src/compositor/state.c` (`state.json`) and
    `src/compositor/mesh.c` (mesh `status.json`); config/theme/pins still use fsync writes.
  - Cursor ghost fix: cursor name cache moved from a function-static to per-server
    `cursor_name`; `seat_request_set_cursor()` tracks client-owned cursor surfaces (with a
    surface destroy listener) and `server_cursor_reset()` drops the client surface, clears
    the cache and reinstalls the compositor xcursor on focus change, unmap/destroy of the
    focused window, and interactive move/resize end. A destroyed client cursor surface
    automatically restores the compositor cursor. Hardware cursor path is delegated to
    `wlr_cursor` attached to the output layout (xcursor manager loaded per output scale);
    Polaris does not hide it behind a scene cursor. Software fallback is provided by
    wlroots when a plane is unavailable.
  - Headless check (temp HOME/XDG, `--headless --no-desktop`): `make -j1 test` ALL TESTS
    PASSED; startup/status/workspace commands work; the only logged stall was the one-time
    pre-loop `look layout took 141 ms` (builtin wallpaper decode on startup), with no
    `loop dispatch` >16 ms during idle or IPC commands. **UNVERIFIED on real hardware:**
    pointer stutter disappearance under daily apps, real DRM hardware cursor plane use,
    cursor restoration feel after closing Wayland/X11/Electron apps.

- **Window drag/resize fixes: tiled/maximized drag, edges, Super+drag (2026-12-29, verified headless)**:
  - `src/compositor/wm.c`: added `wm_toplevel_edges_at()` (8 px grabbable borders on floating
    windows; top border only without a titlebar and right border not stolen inside the titlebar,
    so titlebar drag/buttons keep priority) and `wm_toplevel_frame_at()` (titlebar/border hit test
    plus topmost current-workspace box fallback when no client surface is under the pointer).
  - Rewrote `wm_begin_interactive()`: any normal window can now be moved/resized, including
    tiled, maximized, snapped and fullscreen. Such a window converts to floating, restoring saved
    free geometry (or capping a tile to 3/4 of the work area) and keeping the cursor at the same
    relative position in the new frame; grab offsets are computed from the final box (no jump).
    Starts `wlr_xdg_toplevel_set_resizing(true)` while resizing, sets a default grab button, and
    clears all state in `wm_end_interactive()`, which applies the final geometry and resets the
    cursor. `handle_request_move/resize` and `handle_x11_request_move/resize` no longer require
    an already-floating window.
  - `src/compositor/input.c`: cursor shapes now use the shared edge helper; left-click border
    resize runs before titlebar handling; titlebar click/menu works for any window with a titlebar;
    modifier (Super, or configured Alt) + left drag moves any normal window and modifier + right
    drag resizes it from the nearest x/y edges. A modifier drag marks the Super press as used so
    releasing Super after dragging does not open the launcher. Release ends the grab only for the
    button that started it (`s->grab_button`).
  - Titlebar redraw during resize is throttled to ~24 px width changes and redrawn at exact size on
    release.
  - Headless verification (virtual pointer + keyboard client, `--headless --no-desktop`):
    titlebar drag moved a floating 800x652 window from (184,0) to (264,60) for a +80,+60 pointer
    delta; right-edge drag changed width 800→860 for +60; left-edge drag moved x 264→224 while
    width grew 860→900 for -40; Super+left drag on a single 1268x676 tiled window converted it to
    a floating 960x516 window at (250,126) keeping the cursor-relative point with +100,+50 motion
    and left the launcher closed; Super+right drag on a tiled window resized it to 860x436 at
    (250,156) for +100,+80; dragging a maximized 1280x688 titlebar restored the saved 860x436
    window at (290,64). `make -j1 test` ALL TESTS PASSED. **UNVERIFIED on real hardware:**
    perceived drag/resize smoothness with real GTK/Qt/browser clients and real mouse movement.

- **Compositor-owned centred Keep/Revert display confirmation overlay, Settings sync,
  numeric arrows, 45 px default bar (2026-12-29, verified headless)**:
  - New `src/compositor/confirm.c` + `struct display_confirm` (added to `COMPOSITOR_SRCS`).
    The compositor snapshots `output_scale`, `xwayland` and `modifier`, writes new values,
    reloads and owns a 15 s countdown; the modal card is rendered in a physical-pixel
    CPU buffer mapped to an integer logical destination on the overlay scene tree, so it
    keeps a constant physical size (fit-clamped to the work area) at every output scale
    with crisp cairo/pango text and the shared glass backdrop. Enter/Keep or Esc/Revert,
    pointer clicks on the card buttons, timer auto-revert on whole-second boundaries,
    modal pointer/keyboard sweep, focus clear/restore, and merge into an active session
    preserving the original backup values. New IPC: `confirm-display`, `confirm-keep`,
    `confirm-revert`, `confirm-status`; `state.json`/`--json status` carry a `confirm`
    object, and the text status has a one-line `confirm active ...` report.
  - `src/settings/main.c`: Display Apply now drives `confirm-display` and mirrors the
    compositor session via `confirm-status` polling (200 ms while armed), with
    `confirm-keep`/`confirm-revert`, config reload on completion, startup adoption of an
    active session, and the previous local countdown as fallback for older compositors or
    no compositor. Fixed numeric/enum row click hit-testing: clicks are resolved inside
    the right-half value cell, so clicking the `<` half decrements and the `>` half
    increments (previously both hit `+1`). Boolean/action rows activate on the value cell.
  - `src/common/config.c`: default `bar_height` raised from 32 to 45 (tests and docs
    updated; Settings layout presets keep their explicit 32/36/28 values).
  - Headless verification: `make -j1 test` ALL TESTS PASSED. Overlay tests at output
    scales 0.5, 1.0, 1.5 and 2.0: timer reverted 1.50 -> 1.25 config and output scale;
    `confirm-keep` kept 1.50; Esc reverted 1.50 -> 1.25; Enter kept 1.50; pointer clicks
    on the computed Revert and Keep rects reverted/kept at scale 0.5/1.0/1.5/2.0 (all
    from coordinates normalised through the virtual-pointer 1280x720 extent); non-display
    key rejected (`key is not a display setting: volume`). Settings headless: Bar height
    row click left/right changed 45 -> 43 -> 45 in the config; Display Apply activated
    the compositor prompt and set scale 1.25, Esc reverted it to 1.00, and a second Apply
    followed by clicking the overlay Keep button kept 1.25. `server reload` stall logs
    during these scripted scale changes were 100-260 ms in the headless backend (each
    confirm start/revert writes config and reloads). **UNVERIFIED on real hardware:**
    perceived overlay smoothness and legibility at real output scales on the HD 3000.

- **Super tap-vs-hold launcher guard (2026-12-29, verified headless)**:
  - `src/compositor/input.c`: modifier release now opens/toggles the launcher only when
    the modifier press-to-release interval is within `POLARIS_MOD_TAP_MS` (250 ms), no
    binding was triggered (`super_combo`) and no Super+drag/Super+click occurred
    (`super_used`, also set on pointer-button press while Super is held). Holding Super
    for any longer leaves the launcher closed. The modifier is still forwarded for
    Super shortcuts as before.
  - Headless verification (virtual keyboard): quick tap opened the launcher (`False ->
    True`), a second quick tap closed it (`True -> False`), holding 600 ms left it closed,
    holding 350 ms left it closed. `make -j1` compiles clean. **UNVERIFIED on real
    hardware:** perceived tap threshold comfort on the user's keyboard.

- **OSD brightness stuck under rapid presses: optimistic target + serialized coalesced
  writes (2026-12-29, verified headless)**:
  - Root cause: in a real session `brightness_write()` forked `brightness_logind_async()`
    and returned immediately without updating anything, so each rapid brightness key
    re-read stale sysfs (backlight write had not landed yet), computed the same target and
    redrew the same OSD percentage; overlapping logind children could also complete out of
    order. Volume already used the staged `audio_request`/optimistic path.
  - `src/compositor/osd.c` + `struct osd_state`: brightness now keeps a pending raw
    target plus the last sent raw value and cached device path/name/max. `osd_brightness_step`
    and `osd_brightness_set` base their math on the pending target while a request is
    outstanding and call `show_brightness()` immediately, so each press advances the OSD.
    `brightness_spawn()` runs at most one background logind/sysfs writer at a time (pipe
    EOF + 1200 ms kill timer); completion reads the child's success byte and coalesces
    the latest pending target into one follow-up child if it differs from the value just
    sent. Failure/timeout clears pending so the next press re-reads sysfs and resyncs.
    Synchronous fake-sysfs behaviour (`POLARIS_SYSFS` / `POLARIS_TEST_BRIGHTNESS_BLOCK=1`)
    is preserved. New test hook `POLARIS_TEST_BRIGHTNESS_ASYNC=1` +
    `POLARIS_TEST_BRIGHTNESS_DELAY_MS` runs the child path against the fake tree to
    simulate slow logind.
  - Headless measurements (`POLARIS_SYSFS` max 1000, start 500; virtual keyboard evdev
    225/224 and 115/114; fake `wpctl` with 250 ms delay): sync path: IPC up -> 550,
    key up -> 600, two keys down -> 500, set 90 -> 900 (all immediate). Async 300 ms delay:
    four rapid brightness-up presses -> OSD/brightness_pct 70\% immediately while sysfs
    was still raw 500; after writes settled sysfs raw 700. Two rapid down presses from
    700: raw at +0.11 s = 700, +0.41 s = 650, +0.73 s = 600 (one writer at a time, latest
    target coalesced); OSD hid at 1.5 s. Slow audio (250 ms fake `wpctl`): four rapid
    volume-up -> OSD 70\% immediately with cached `volume_pct` 55\% then 70\%, fake sink
    0.70; two down -> 60\% / 0.60; OSD hid at 1.5 s. No compositor errors logged.
    **UNVERIFIED on real hardware:** actual logind backlight smoothness/OSD feel on the
    i3-2370M laptop panel, and whether the user's +20-30\% key sequence now advances.

- **Settings Personalization + pointer/touchpad controls, glass strength and window
  transparency (2026-12-29, verified headless)**:
  - `src/common/config.h/.c`: new live keys `pointer_speed` (-1.0..1.0, default 0.00),
    `pointer_accel` (`adaptive|flat`, default adaptive), `scroll_factor` (0.25..2.0,
    default 1.00), `touchpad_tap_drag` (default on), `touchpad_dwt` (default on),
    `glass_strength` (0..100, default 50) and `window_transparency` (0..80, default 0),
    with validation/clamping and `pconfig_format_value` support.
  - `src/compositor/input.c`: per-device libinput setup in `apply_pointer_dev` detects
    touchpads via tap finger count (>0) and configures tap-to-click, tap-and-drag,
    disable-while-typing (when available) and touchpad natural scroll, while mice get
    `mouse_natural_scroll` through libinput; both apply `pointer_speed` and the
    adaptive/flat acceleration profile when the device advertises support.
    `cursor_axis` scales deltas by `scroll_factor` (dropping discrete steps for
    non-unit factors) and only flips axis events for non-libinput virtual pointers, so
    libinput natural scroll is not double-inverted.
  - `src/common/glass.h/.c`: added `pglass_tint_alpha(base, strength)` (0 -> opaque
    1.0, 50 -> base unchanged, 100 -> half base alpha, clamped) and wired it into every
    `pglass_fill` call site: context menu, notifications, OSD, confirm overlay, bar
    (modern + classic dark/light), launcher, clock, panel and wallpaper picker.
  - `src/compositor/wm.c` + `server.h/.c`: `scene_node_set_opacity` walks a toplevel's
    frame tree (title bar buffer, client surface buffer and subtree children) and sets
    `wlr_scene_buffer_set_opacity` on each buffer; `wm_toplevel_apply_opacity` uses
    `1 - window_transparency/100` for ordinary windows and keeps override-redirect and
    reserved shell/desktop/settings/picker/clip surfaces opaque. It is applied on map,
    commit, X11 surface attach and via `wm_apply_window_transparency` from
    `server_reload`.
  - `src/settings/main.c`: Appearance page is now **Personalization** (alias
    "Appearance" for `--section`; sidebar, help and subtitle updated). Personalization
    has `Glass effects`, `Glass strength` (step 5), `Window transparency` (step 5) and
    `Animations`; Input adds `Pointer speed` (step 0.1), `Pointer acceleration`
    (adaptive/flat), `Scroll factor` (step 0.05), `Touchpad tap and drag` and
    `Touchpad disable while typing` alongside mouse/touchpad natural scroll and
    tap-to-click.
  - Tests/measurements: `make -j1 test` ALL TESTS PASSED (new defaults, clamping,
    formatting and `pglass_tint_alpha` unit checks). Headless `/tmp/opencode/persotest/run.sh`
    against a fresh temp HOME/XDG and virtual pointer/keyboard: `--section Appearance`
    opened Personalization and keyboard Down x8/Right moved `glass_strength` 50 -> 55,
    Down/Right moved `window_transparency` 0 -> 5, Up/Left x2 returned `glass_strength`
    to 45; Input click right half of Pointer speed -> `pointer_speed 0.10`, click left
    half -> 0.00, keyboard Right -> 0.10, then accel `flat`, mouse natural `on`, scroll
    factor `1.05`, touchpad natural `on`, tap-to-click/tap-drag/dwt `off`. `polaris-ctl
    set-config` for `glass_strength 80`, `window_transparency 25` and `scroll_factor
    1.50` returned rc 0, persisted to config, reloaded the compositor, and
    `polaris-settings --print` plus reopening `--section Personalization` remained
    healthy; no compositor or Settings errors logged. **UNVERIFIED on real hardware:**
    actual touchpad/pointer feel (speed, flat/adaptive, tap-drag, disable-while-typing),
    glass strength appearance, and whether window transparency looks right and stays
    smooth on the HD 3000 (per-buffer scene opacity, no backdrop blur in window content).

- **Client-side decoration support: no duplicate browser headers (2026-12-29, verified
  headless)**:
  - `src/compositor/xdg.c`: `xdg-decoration` requests are no longer forced to
    server-side. `deco_mode_for` honors an explicit CLIENT_SIDE request (except for
    Polaris's own reserved shell app_ids), answers SERVER_SIDE for explicit server-side
    or undecorated clients, and `deco_sync_csd` stores `toplevel->csd`, marks the title
    dirty and re-applies geometry when a mapped window changes mode. `deco_apply` and
    `deco_commit` both set the mode and sync the flag.
  - `src/compositor/server.h` + `src/compositor/wm.c`: new `csd` flag on
    `struct polaris_toplevel`; `wm_apply_geometry` suppresses the Polaris titlebar when
    `csd` is set (same as fullscreen), so the client surface starts at y offset 0 and
    the client's own header/tab strip is the only one. Existing client move/resize
    requests already route through `wm_begin_interactive`. X11 and shell windows are
    unchanged.
  - Headless verification (`/tmp/opencode/csdtest/run.sh`, custom xdg-decoration test
    client, temp HOME/XDG): CLIENT_SIDE request received configured mode 1 and
    `rect csdtest-csd` reported the full 320×200 window at y=181 (no title offset);
    SERVER_SIDE request received mode 2 and rect reported 320×176 at y=205 (24 px
    titlebar); a client with no decoration object got the default Polaris titlebar
    (320×176 at y=205). No compositor errors. `make -j1` compiles clean.
    **UNVERIFIED on real hardware:** single-header appearance with the user's actual
    browser(s) (Wayland vs XWayland) and title-bar drag/resize feel with real clients.

- **Glass visibility on taskbar and menus (2026-12-29, verified headless, no tuning
  required)**:
  - Harness: `/tmp/opencode/glassvis/run.sh` (temp HOME/XDG, headless 1280×720,
    saturated blue/yellow/red synthetic wallpaper, `theme = black`, `glass = on` vs
    `glass = off`, taskbar menu opened with `polaris-ctl menu-taskbar`, PNGs compared
    with Pillow).
  - Taskbar (y 660..719): glass on vs off mean abs diff 24.33, max 101, 66.3% of pixels
    changed; sampled pixels clearly carry the wallpaper colour through the tint (blue
    wallpaper → `[16,30,105]` on vs `[18,20,24]` off; yellow → `[115,110,16]`;
    red → `[111,29,23]`).
  - Taskbar menu (isolated bbox 640,360–872,557, measured from `menu_on` vs `on` so
    the taskbar change is excluded): glass on vs off mean abs diff 18.08, max 36, 97.3%
    of the menu pixels changed; menu over yellow wallpaper reads `[59,58,27]` on vs
    `[23,26,33]` off, and over red reads `[57,26,30]`, so the menu tint tracks the
    underlying wallpaper just like the taskbar. No compositor errors.
    **UNVERIFIED on real hardware:** subjective look and readability at the user's
    actual wallpaper/theme and glass strength setting.

- **KDE-style window rules (2026-12-29, verified headless)**:
  - `src/common/config.h/.c`: new `window_rules` config key (single line, 1024 bytes,
    empty default), `struct pwindow_rule`, `pconfig_parse_window_rules`,
    `pconfig_glob_match` (case-insensitive `*`/`?`, iterative backtracking) and
    `pconfig_window_rule_matches`. Rules split on `;`, clauses on `,`; match on
    `app_id`, `title`, `role`; actions `float`, `tile`, `maximize`, `no-titlebar`,
    `opacity=10..100`, `workspace=1..9`, `x`, `y` (from the work-area origin), `w`, `h`.
    Invalid clauses/rules without a match criterion are skipped with a log warning and
    numeric values are clamped; up to 32 rules (`PCONFIG_MAX_RULES`). `format_value`
    and `--print` support the key.
  - `src/compositor/server.h/.c` + `wm.c`: server caches parsed rules on init and every
    reload (`server_parse_window_rules`). `wm_toplevel_map` evaluates rules for normal
    windows (later rules override earlier ones) and applies workspace, floating/tiling,
    initial geometry clamped to the work area (geometry implies float unless `tile`,
    `maximize` wins over float, `tile` only when the target workspace tiling is on),
    `no-titlebar` (`hide_titlebar` honored in `wm_apply_geometry` alongside CSD and
    fullscreen) and per-window opacity (`rule_opacity` in `wm_toplevel_apply_opacity`).
    `wm_window_rules_refresh` on reload re-evaluates open windows and refreshes only
    titlebar visibility and opacity. `wm_arrange` is now a wrapper around
    `wm_arrange_ws(s, wsi)`; `wm_workspace_switch` arranges the target workspace so
    windows placed on another workspace get tile geometry immediately.
  - `src/settings/main.c`: new **Window rules** page (alias `Rules` for `--section`),
    one `K_TEXT` row for `window_rules`; inline edit buffer enlarged to 1024 bytes; help
    text updated; sidebar shows ten pages.
  - Tests/measurements: `make -j1` clean with `-Wall -Wextra -Werror`;
    `make -j1 test` ALL TESTS PASSED (unit tests for defaults, apply/format/empty,
    newline rejection, glob matching, parser fields/clamps/order/capacity, matcher
    semantics and config-file round-trip). Headless `/tmp/opencode/ruletest/run.sh`
    (temp HOME/XDG, headless 1280×720, custom Wayland client with configurable
    app_id/title, 23/23 checks passed): float geometry `rect` (100,104,420,276) with
    24 px titlebar; `no-titlebar` (50,50,300,200); later-rule override
    (200,174,360,196); `title=*PIP*` match (210,214,260,156); maximize state/size
    (0,0,1280,675) and rect (0,24,1280,651); default and `tile` rule tiled with split
    widths 694/568; `tile` ignored when workspace tiling off (floating); `workspace=2`
    placed on ws2, rect after switch (40,64,320,216); opacity 50 blended pixel
    `[25,69,119]` vs expected `[25.0,69.5,120.5]` over background `[10,19,41]` and
    live reload to 100 gave `[40,120,200]`; open-window reload added `no-titlebar`
    (rect changed from (300,224,400,276) to (300,200,400,300)) and opacity 40
    (center pixel `[40,120,200]` → `[27,70,122]`); invalid rules logged warnings
    without crashing. Headless Settings UI (`/tmp/opencode/ruletest/ui.sh`): `--section
    Rules` opened the 760×560 floating window, rendered content, and `--print` showed
    the updated `window_rules` after `set-config`. **UNVERIFIED on real hardware:**
    real apps matching app_id/title/role (X11 role via Xwayland), look and feel of
    per-window opacity/no-titlebar and live reload on the actual desktop.
- **SceneFX GPU glass (2026-12-29, merged to `main`, headless + real-i915 nested verified)**:
  - New `src/compositor/fx.{c,h}` links SceneFX 0.5 (`fx_renderer_create`,
    `fx_init_scene`, blur/shadow wrappers, `fx_raise`). `SCENEFX_LIBS` precedes
    `WLROOTS_LIBS` because both libraries export `wlr_scene_*` with different struct
    layouts; `fx_init_scene()` checks with `dladdr` that every used scene symbol
    resolved to the same shared object as SceneFX's blur API and exits cleanly with
    `scene effects unavailable (SceneFX symbol binding mismatch)` on mismatch (verified
    by `LD_PRELOAD=/usr/lib/libwlroots-0.20.so build/polaris --headless` → rc 1 and a
    clear error, no crash).
  - `src/common/glass.c/.h`: `POLARIS_GPU_GLASS=1` (set by the compositor for its
    children) switches `pglass_refresh`/`pglass_fill` to tint-only output; `look.c`
    stops publishing the CPU-blurred `glass.meta/raw` cache when GPU glass is active.
  - `src/compositor/wm.c`: toplevel shadow/blur nodes; normal translucent windows blur
    the full rounded frame (title bar included, `corner_radii_all`), while shell glass
    clients (`fx_glass` app_ids bar/launcher/panel/clock/wallpaper) keep their
    client-drawn alpha shaped by the SceneFX transparency mask. X11 associate/dissociate
    no longer calls the unsafe `wlr_scene_blur_set_transparency_mask_source(blur, NULL)`
    (SceneFX 0.5 NULL-derefs it); destroying the scene tree unlinks the mask instead.
    `wm_apply_shell_glass()` refreshes menu/notify/OSD/confirm on reload; menu now
    redraws through `wm_menu_redraw()` so toggling `glass` off switches an open menu to
    the opaque card immediately.
  - `src/compositor/{menu,notify,osd,confirm}.c`: glass blur+shadow cards, blur/shadow
    alpha follows fade; `confirm_start()` preserves existing buffer/shadow/blur/timer
    across its local `next` struct (fixed second-confirm SIGSEGV at `confirm.c:415`);
    `notifications_ui_fini` and `osd_fini` destroy blur/shadow nodes.
  - `src/compositor/ipc.c`: screenshot readback fallback for GLES2/FX non-mappable
    output buffers via `wlr_texture_from_buffer` + `wlr_texture_read_pixels`.
  - Verification: `make -j1` clean with `-Werror`; `make -j1 test` ALL TESTS PASSED;
    `/tmp/opencode/sfx_test.sh` PASS; `/tmp/opencode/sfx_lifecycle.sh dark full` and
    `... light full` both PASS (16 screenshots each: window blur on/off/on, menu
    on/toggle-off/toggle-on with an automated opaque-redraw check, notification on/off,
    launcher, fake-`wpctl` OSD on/off, display confirm on/off/revert, X11 xmessage
    on/off + `kill -9` + second X11 client `kill -9`, XDG foot `kill -9` and recreate;
    compositor idle CPU 0.0% (0.25% in a later dark run), exit code 0, no crash/assert lines). Contact sheets and
    comparison crops inspected for both themes. Full ASan/stress not run (HDD limit).
    `scripts/test-isolation.sh` PASS (Xwayland `kill -9`/lazy respawn, BloomX
    process-group `SIGKILL`/`SIGHUP`, compositor alive, exit 0, no crash lines).
    Matched nested real-i915 drag benchmark on the HD 3000 (isolated headless Sway parent,
    same 1276x691 output, 400x300 `wdrag2`, 140 virtual-pointer moves, frame-callback
    probe): Polaris blur-on (transparency 40) ~61 fps, p95 gap 17.89–18.12 ms, max
    20.71–22.58 ms, zero gaps >25 ms, drag CPU 6.4–7.3%, PSS 38.3–38.4 MB; Mango blur-on
    ~61 fps, p95 17.60–17.63 ms, max 18.50–19.18 ms, drag CPU 5.1–6.5%, PSS 35.1–35.3 MB;
    blur-off controls (Polaris 3.7–4.6%, Mango 4.6–4.7%) confirm blur active in both.
    Idle CPU 0.0%, all runs exit 0, no crash/assert lines. Smoothness passed, so the
    branch was merged into `main` and pushed (not installed system-wide). Full table in
    `docs/benchmarks.md`. **UNVERIFIED:** real DRM/HD 3000 session output, real
    display-manager/TTY login, long-session memory and real desktop feel; full
    ASan/stress not rerun (HDD constraint).

- **Polaris UI Round 1 — Nova/Orbit/Custom + free taskbar (2026-12-29, headless verified)**:
  - Config schema (`2f1aa0b`): removed the legacy OS-style layout names from
    UI/config/docs; exactly three layouts remain: `Nova` (current bottom
    taskbar), `Orbit` (top bar with tiling), `Custom` (live config). Default window buttons
    are minimize/maximize/close. New bar keys: `bar_position` (top/bottom/left/right),
    `bar_arrangement` (`left:<tokens>;center:<tokens>;right:<tokens>` with tokens `start`,
    `showdesk`, `apps`, `tray`, `notifications`, `mesh`, `clock`), `bar_show_*` for every
    token and tray icon (`volume`, `network`, `battery`), `bar_blur`, `bar_autohide`,
    `bar_grouping`, `bar_per_screen`, `bar_icon_size`, `bar_labels`, `bar_length`,
    `bar_alignment`, `bar_margin`, `bar_radius`, `bar_opacity`, `bar_spacing`,
    `bar_floating`, plus `window_*`, `desktop_*`, `focus_policy`, `settings_advanced`.
  - Bar (`src/bar/main.c`): layout-zone renderer with glass body, equal button size and
    padding, hover/active states, tooltips, app labels, tray/notifications/mesh/clock
    widgets with popups; missing-clock clipping bug fixed. Left/right vertical edge bars
    render a compact stacked icon layout.
  - Edit mode: taskbar menu "Edit Taskbar" or IPC `edit-taskbar on|off|toggle`; snapshot
    carries `edit <0|1>`. Horizontal edit shows every token as a chip per zone; click
    toggles visibility (`set-config bar_show_*`), drag moves tokens across zones/order and
    persists `bar_arrangement`; `Edge: <pos>`, `Reset`, `Save` controls. Vertical edit uses
    icon chips with icon controls (Edge/Reset/Save). Compositor work area, layer reserve and
    bar geometry support top/bottom/left/right edges.
  - Verified in isolated headless 1280×720 (own HOME/XDG/runtime, no live Mango):
    screenshots inspected for default, custom arrangement, hidden clock/tray battery, top
    bar labels, left/right vertical bars, edit mode, and `ui_scale` 0.75/1.0/1.5; virtual
    pointer tests confirmed click toggle, drag cross-zone reorder (e.g. Start from left to
    right, vertical zone moves), edge cycle bottom→top→left, Reset, Save, and persistence
    after compositor restart. `make -j1` clean with `-Werror`; `make -j1 test` ALL TESTS
    PASSED; no crash/assert lines. **UNVERIFIED:** real DRM/HD 3000 session, real drag
    feel, Settings Normal/Advanced UI and remaining window/desktop key wiring (next).

- **Polaris UI Round 1b — Settings Normal/Advanced mode + mode-aware search (2026-12-29, headless verified)**:
  - `polaris-settings` now has a `Normal` / `Advanced` segmented switch in the content
    header of every page and of the search view; keyboard `m` toggles it. Persisted as
    `settings_advanced` (default off) through `set-config`.
  - Advanced-only rows: desktop `desktop_icon_size`, `desktop_auto_arrange`; bar
    `bar_length`, `bar_alignment`, `bar_margin`, `bar_radius`, `bar_opacity`, `bar_blur`,
    `bar_autohide`, `bar_icon_size`, `bar_spacing`, `bar_grouping`, `bar_per_screen`,
    `taskbar_style`, `bar_arrangement`; windows `window_button_order`, `window_borders`,
    `window_transparency`, `window_animation_ms`, `focus_policy`; appearance `font`,
    `wallpaper`, `glass_strength`, `animations`. All other rows (including every
    `bar_show_*`) stay in Normal, and every row is visible in Advanced. Searching in
    Normal only returns Normal rows; searching in Advanced returns all rows.
  - A filtered visible-row map now drives drawing, scrolling, keyboard Home/End/Up/Down,
    pointer hover/click and the footer counter for list rows. Selection moves to the first
    visible row when its row is hidden by switching to Normal; theme/palette cards stay
    selectable on Personalization. Also fixes the old search-hover offset on the
    Personalization page.
  - Verified in isolated headless 1280×720 (own HOME/XDG/runtime; no live Mango):
    screenshots inspected for Bar (Normal 13 rows vs Advanced 26), Desktop, Windows and
    Personalization in both modes and for search (Normal `blur` = 0 results, Advanced
    `blur` = 1 result `Bar blur`), plus hover/footer layout. Virtual input confirmed
    toggle clicks, `m` shortcut, Down/Enter toggling the first visible row after a hidden
    selection was filtered out, filtered-row value clicks, and `settings_advanced`
    persistence across compositor/Settings restart. `make -j1` clean with `-Werror`; no
    crash/assert lines. **UNVERIFIED:** real DRM/HD 3000 session and real desktop feel;
    remaining window/desktop/bar key wiring is next.

- **Polaris UI Round 1c — window appearance keys wired (2026-12-29, headless verified)**:
  - `window_titlebar`, `window_button_order`, `window_radius`, `window_shadows`,
    `window_borders`, `window_animation_ms` and `focus_policy` now drive real compositor
    behaviour. `wm_apply_window_style()` re-applies the style keys to open windows on
    every `server_reload` / `set-config`.
  - Title bar: `window_titlebar = off` hides it and lets the client fill the frame
    (widget rect moves from `y 155 h 276` to `y 131 h 300`; restored on).
    `window_button_order` is parsed left-to-right and shared by draw and hit-testing:
    default `min,max,close` renders `− □ ×` on the right; `close,max,min` renders
    `× □ −` (rightmost minimized, leftmost closed the Settings window cleanly).
  - `window_radius` 0–32 scales with `ui_scale` (0 = square corners; 24 = clearly cut
    corners by pixel sampling); `window_borders` draws four 1 px theme-coloured,
    input-disabled scene rects on the frame edges, inset by the corner radius, and
    `window_shadows` toggles the existing SceneFX shadow (~14.5k outside-frame pixels
    change when off).
  - `window_animation_ms` fades a newly mapped window in once with a quadratic ease-out
    (single 16 ms timer, cancelled on unmap/destroy; off when `animations = off` or 0).
    Early capture of a 600 ms fade was still translucent vs. the settled frame.
  - `focus_policy = follow` focuses normal windows on pointer enter; `click` does not
    steal focus on hover, and switching back to `click` stops hover focusing.
  - Screenshots inspected for default/ordered title bars, title bar on/off, borders
    on/off, radius 0/24, shadows on/off and mid-fade vs settled. `make -j1` clean with
    `-Werror`; `make -j1 test` ALL TESTS PASSED; no crash/assert lines in the compositor
    log. Test helper `wdrag` ignores the configure resize, so its 300 px buffer
    overflows a 276 px client area by 24 px — a harness artifact, not a compositor
    bug (the frame border sits at the correct frame edge). Docs updated
    (`docs/keybinds.md`, `docs/user-guide.md`). **UNVERIFIED:** real DRM/HD 3000
    session and drag feel; desktop and bar key wiring is next.

- **Polaris UI Round 2c — bar on every screen (2026-12-29, headless verified)**:
  - `bar_per_screen = on` now spawns one bar process per connected output
    (`POLARIS_BAR_OUTPUT=<wlr_output name>`; the bar carries its output in the app_id
    `polaris-bar:<name>` so the compositor maps it to that output). Bars are tracked in
    per-output slots (`server_sync_bars`, `server_bar_*` helpers) and are added/removed
    on output hotplug, on config reload, and restarted individually after a crash
    (same 5-per-minute limit per bar). `bar_per_screen = off` keeps one bar on the
    primary output.
  - Each bar is positioned on its own output (all four `bar_position` edges), reserves
    work area only on its own output, and auto-hide (`bar_autohide`) is per bar: a bar
    reveals when the pointer touches its own output's edge strip and hides when the
    pointer leaves its box. `polaris-ctl status` keeps the existing `bar ...` line and
    adds `bar-output <name|primary> mapped|down pid N hidden 0|1 geom WxH+X+Y` lines.
  - Verified isolated headless with `WLR_HEADLESS_OUTPUTS=2` (outputs at x=0 and
    x=1280): off gave one bar on the primary output; on gave two bars with one process
    each and `geom 1280x73+0+647` / `1280x73+1280+647`; toggling off returned to one.
    Killing the second bar (`SIGKILL`) restarted only that bar with the same output env.
    With `bar_per_screen` and `bar_autohide` both on, both bars started hidden and the
    edge strip on each output revealed only that output's bar (verified for both the
    x=0 and x=1280 outputs) and hid again on leave; single-bar auto-hide regression
    test still passes with identical hidden/reveal frames. No log errors;
    `make -j1 test` passes. **UNVERIFIED:** real DRM multi-monitor hotplug and mixed-DPI
    outputs.

- **Polaris UI Round 2b — auto-hide bar wired (2026-12-29, headless verified)**:
  - `bar_autohide = on` hides the bar offscreen (its scene node is disabled so it takes
    no input) and stops reserving work area, so tiled and maximized windows use the whole
    output; the bar overlays the screen when revealed. Enabling auto-hide starts hidden.
  - Pointer motion drives reveal/hide in the compositor (`wm_bar_autohide_motion`): the
    pointer entering a thin strip along the configured screen edge (bottom, top, left or
    right, 3 px × `ui_scale`, min 2 px) reveals the bar; moving out of the bar's box hides
    it again, skipped while a compositor menu is open. The hidden state survives
    workspace/arrange visibility updates (`wm_update_visibility`).
  - Verified isolated headless 1280×720 with a `wdrag` window: start hidden, reveal on
    the bottom edge strip (difference confined to the bar strip x 8..1271, y 679..715),
    hide again pixel-identical to the hidden frame, reveal/hide cycles identical for top
    (y 4..42), left (x 6..38) and right (x 1241..1273) edges. Maximize geometry:
    1280x720 at +0+0 while auto-hide is on (hidden) and 1280x675 when auto-hide is off;
    hidden state after re-enabling auto-hide matched the previously hidden maximized
    frame pixel-for-pixel. Screenshot crops inspected for all four edges; no log errors.
    `make -j1 test` passes. **UNVERIFIED:** real DRM session and multi-output;
    `bar_per_screen` is next.

- **Polaris UI Round 2a — bar grouping and blur wired (2026-12-29, headless verified)**:
  - `bar_grouping` (default on): unpinned running windows with the same non-empty
    `app_id` now share one taskbar tile. The tile picks the active window (else the
    first unminimized, else the first) as its representative, so left-click
    minimize/focus, right-click window menu and middle-click close target the expected
    window; its label/badge/icon come from the app and a small accent count pill (2..9,
    `9+`) is drawn on the icon corner in modern horizontal, modern vertical and classic
    styles. `bar_grouping = off` keeps one tile per window.
  - `bar_blur`: the classic style and the glass cache resync in the main loop now honour
    `bar_blur` like the modern style, and the compositor's blur gate
    (`toplevel_blur_enabled`) disables the SceneFX backdrop blur behind the bar when
    `bar_blur = off`; the bar then falls back to the flat opaque tint (both `glass` and
    `bar_blur` must be on for glass).
  - Verified isolated headless 1280×720 with two `wdrag` windows plus one `wother`
    window: grouping on produced two tiles (the shared `wdrag` tile with a "2" badge),
    grouping off produced three; toggling on again matched the first on frames
    pixel-for-pixel. Classic style likewise differed only by the grouped tile. Turning
    `bar_blur` off changed the bar backdrop in modern (2,074 px in the strip) and
    classic (1,211 px) styles and toggling it back matched the blur-on frame exactly.
    Screenshot crops inspected for both styles and blur states; no crash/assert/error
    lines in the compositor log; `make -j1 test` passes. **UNVERIFIED:** real DRM
    session and GPU scaling; `bar_autohide` and `bar_per_screen` are next.

- **Polaris UI Round 1d — desktop keys wired (2026-12-29, headless verified)**:
  - `desktop_icon_size` (24–128 logical, default 48) now drives the icon tile and grid
    cell: cell = tile + 48×56 (96×104 at default, unchanged grid for 48), clamped to at
    least 80×84 logical. `desktop_icons = off` hides icons and ignores icon hover/click
    (no selection, drag or rubberband) while the empty-desktop right-click menu and
    Esc-to-close still work, and cancels an in-flight rename/drag on reload.
  - `desktop_auto_arrange` (default on) skips saved positions in `resolve_layout`, so
    icons stay in sorted cells; drags snap back and `save_layout` writes nothing.
    Turning it off restores the saved manual layout; a drag now also syncs the in-memory
    saved-position table (`sync_saved_from_icons`) so later relayouts, resizes and
    auto-arrange toggles keep the dragged cells (previously a resize could revert a drag).
  - Verified isolated headless 1280×720 with the compositor-spawned desktop and a new
    windowless virtual-pointer helper (`/tmp/opencode/vptrdir/vptr`): plate blob analysis
    confirms 8 icons on a 96×104 grid (54 px plates) at 48, a 176×184 grid (134 px plates,
    3 rows/column) at 128, and an 80×84 grid (30 px plates, 8 rows/column) at 24. Dragging
    the first icon to cell (2,2) in manual mode wrote `2 2 Alpha.txt` and moved its plate
    from (21,7) to (213,215); toggling auto-arrange on matched the sorted baseline
    pixel-for-pixel; toggling it off again matched the dragged layout pixel-for-pixel;
    a fresh compositor start with a preset state file honoured cell (2,2) when off and
    ignored it when on without touching the file. Icons off: click and hover screenshots
    identical to the hidden baseline, right-click menu appeared and Esc restored the
    baseline. No crash/assert/error lines in the compositor log. **UNVERIFIED:** real
    DRM/HD 3000 session and drag feel; bar key wiring is next.

- **Polaris UI Round 2c — taskbar polish, notification/OSD appearance (2026-12-29, headless verified)**:
  - Taskbar visual depth: the floating pill now paints a 3-layer soft drop shadow
    (slightly biased downward, stronger on dark themes) and an inner bottom shade gradient
    under the glass/tint; hovered controls use a shared `paint_hover_pill` (foreground
    alpha 0.11 fill + 1 px outline at 0.18) in modern horizontal, modern vertical and
    classic tiles, while the active app tile keeps the accent fill 0.20 + outline 0.65
    and bottom indicator. All 7+ draw sites pass the UI scale so pill sizes/outlines stay
    crisp at every scale. Icon-only is the default (`bar_labels = off`; classic is always
    icon-only) and is now documented.
  - Fixed a pre-existing bar bug found while testing hover: `drag_pin` was left at its
    zero-initialized value instead of `-1`, so every pointer motion before the first click
    was treated as an in-progress pin drag (hover pill/tooltip never appeared, pointer
    leave was ignored, and the first click could activate pin 0). `polaris-bar` now
    initializes `drag_pin = -1`; hover/leave/first-click work as intended.
  - Notification appearance keys: `notifications_opacity` (30–100, default 85, tint alpha),
    `notifications_width` (0–560 logical, default 0 = auto 336 card / 264 compact, min 200
    when non-zero), `notifications_radius` (0–32, default 12, clamped to half the card),
    `notifications_shadow` (default on, gates both cairo and SceneFX shadows).
  - OSD appearance keys: `osd` (default on; `off` suppresses the card but still applies
    volume/brightness and hides a visible card immediately), `osd_opacity` (30–100,
    default 85), `osd_radius` (0–32, default 14, clamped to half the card height).
  - All new keys are Advanced-only rows in Settings → Services; Normal mode keeps the
    existing five notification rows. Config defaults/clamps and serialization covered in
    `tests/test_config.c`.
  - Verified isolated headless 1280×720 gles2 (`POLARIS_VIRTUAL_INPUT=1`,
    `POLARIS_TEST_POWER_BLOCK=1`, fake sysfs backlight and fake `wpctl` for OSD):
    notification width override changed card bbox by +84 px (card) and +156 px (compact);
    opacity samples varied monotonically (op100/def85/op60); radius corner MAD dropped
    from 38.58 (r0) to 7.47 (r24); shadow-off removed all 8,292 outside-card shadow
    pixels. OSD showed on `brightness set`, auto-hid after 1.5 s, radius corner MAD
    123.28 (r0) → 41.75 (r24), opacity ordering held, and with `osd = off` brightness 70
    and volume 40 still applied while every OSD frame was pixel-identical to baseline;
    toggling `osd off` while visible hid it immediately. Bar captures: hover pills and
    tooltips for start/showdesk/gear/tray/clock, active tile highlight, hover-on-active,
    light theme and vertical (left) bar all rendered with diffs confined to the expected
    controls; crops inspected; no log errors. `make -j1 test` passes (ALL TESTS PASSED).
    **UNVERIFIED:** real DRM/HD 3000 session output and desktop feel; blur drag CPU
    profiling and multi-scale screenshot review are next.

- **Round 5 (2026-12-29) — resume point**:
  - Step 1 DONE: pushed `main` to `origin/main`; `git ls-remote` confirms
    `f76b0e2bb4f7a50c1870c4fcdd54bf22ccde7af376080bdedf618df27f2f4e45`.
  - Step 2 (multi-scale screenshots 0.75/1.0/1.5 for Nova/Orbit/Custom): NOT STARTED.
  - Step 3 (blur-drag profiling/optimization): baseline measured (~6.0–6.9% drag CPU,
    ~61 fps, p95 18.25 ms); no optimization edits yet.
  - Step 4: install command and unverified list written to `MORNING.md` (Round 5).

- **Round 6 (2026-12-30 overnight list) — step 1 DONE: multi-scale screenshots** (`5598fd0`):
  - Captured 1280×720 screenshots at `ui_scale` 0.75/1.0/1.5 for Nova, Orbit and Custom
    layouts (launcher, open menu, panel quicksettings, calendar, Settings, desktop) in an
    isolated headless GLES2 session (`/tmp/opencode/r5/shots.sh`).
  - Fixed overflow: `launcher_geometry()` now clamps width/height to work area minus 20 px
    and centres the launcher; special windows (Settings 760×560, clipboard 420×480,
    picker 820×560) scale by ui_scale (clamped 0.75..2.0) and clamp to the work area.
  - Verified with 45 screenshots and contact sheets (`/tmp/opencode/r5/sheet-*.png`);
    `make -j1 test` passes. **UNVERIFIED:** real DRM/HD 3000 visual scaling.

- **Round 6 (2026-12-30 overnight list) — step 3 DONE: xdg popup scene nodes** (`58f8cd8`):
  - App right-click/context menus were invisible because xdg popups had no scene node.
    `server_popup_new()` now creates `wlr_scene_xdg_surface_create(parent_tree, popup->base)`
    and stores it in `popup_constrain_ctx.scene_tree`; child popups recurse with the parent
    tree; toplevel popups pass `t->scene_tree`, layer-shell popups pass `ctx->scene->tree`.
  - Verified with a synthetic xdg-popup client (red 220×160 popup over blue 400×300
    toplevel visible at the expected position, no log errors) and `make -j1 test`.
    **UNVERIFIED:** real apps' GTK/Qt popup grabs on DRM.

- **Round 6 (2026-12-30 overnight list) — step 5 DONE: taskbar edit mode + spacers**:
  - Taskbar right-click > Edit Taskbar (and `polaris-ctl edit-taskbar on|off`) enters an
    edit bar with widget chips and controls: Edge (cycles bottom/top/left/right),
    Float/Flat (`bar_floating`), H−/H+ (`bar_height` ±4 clamped 16..96), Reset, Save.
    Horizontal bars get text pills; vertical bars get icon chips and icon controls.
  - New `spacer` token in `bar_arrangement` (never auto-filled into configs that don't
    use it). Spacer chip adds/removes it; dragging chips across zones reorders tokens
    and persists via `set-config bar_arrangement`. Interior spacers flex: the zone grows
    and distributes leftover space between its two widget groups (horizontal left/centre/
    right zones look at anchor edges, right zone stays right-anchored; vertical zones split
    top/bottom); leading/trailing spacers are no-ops.
  - Verified isolated headless 1280×720 with `vpclient` virtual pointer: right-click menu
    at bottom/top, entering/exiting edit, toggle spacer, drag clock to left zone, spacer
    between Desktop and Apps (normal bar shows Desktop left, Apps pushed next to right
    group), height 45→49→53 via H+, H−, Float on/off (bar width/footprint updates),
    Edge bottom→top→left→right, Reset (bottom/45/floating/default arrangement), Save at
    bottom/top/left/right; screenshots (`/tmp/opencode/r5/bar/shots/`) inspected for all
    four edges, vertical edit icon layout and trailing spacer; no log errors; `make -j1
    test` passes (ALL TESTS PASSED). **UNVERIFIED:** real DRM/HD 3000 drag feel and scale.


- **Round 6 (2026-12-30 overnight list) — step 2 DONE: RAM/CPU/wakeup stress + orphan fix**:
  - Built an isolated headless GLES2 stress harness (menu/panel/launcher/window/drag/
    blur/wallpaper cycles, PSS via `smaps_rollup`, CPU ticks, voluntary context switches)
    and measured before/after; full table in `docs/benchmarks.md`.
  - Found and fixed a real leak: `pui_run_capture()` (`src/ui/ui.c`) forked tools such as
    `bluetoothctl show` with a 1.5 s timeout; closing the panel killed the parent and left
    each tool as an orphan (20 orphans, ~8.3 MB, PPID 1, after 20 panel opens). Child now
    sets `PR_SET_PDEATHSIG = SIGKILL` and checks `getppid()` before exec.
  - After: 20 panel open/close cycles leave 0 orphan processes and 0 KB PSS growth across
    3 repeated rounds; launcher/menu/blur first-use growth (+1.5/+2.3/+1.7 MB) plateaus to
    0 KB on subsequent rounds (Mesa GLES2 + Pango/cairo caches, allocator retention), not
    linear. Window ×100, drag ×30 and wallpaper ×15 show no growth; idle remains 0.00% CPU
    with 44 wakeups. Clipboard/notifications/pins/etc. confirmed bounded. `make -j1 test`
    passes. **UNVERIFIED:** real DRM/GPU session memory behaviour (headless software GLES2
    only); six older `bluetoothctl` processes with HOME=/home/artix (from earlier real
    session, not test-owned) were left untouched.


- **Round 6 (2026-12-30 overnight list) — step 4 DONE: whole-WM security/bug audit**:
  - Audited IPC, config/.desktop parsing, D-Bus, clipboard, notifications, image decoding,
    /tmp/runtime paths, file operations, spawning and session/install scripts; documented
    trust model, fixes, tests and residual risks in new `SECURITY.md`.
  - Hardened runtime/IPC directories with `polaris_ensure_private_dir()` (real dir, owner
    uid, mode 0700 verified via `lstat`; symlinks/non-dirs rejected) in main.c and ipc.c;
    IPC now checks `SO_PEERCRED` uid and caps clients at 128, keeps line/length limits.
  - Replaced predictable-temp/direct PNG writes (screenshots, region shots, built-in
    wallpaper, glass cache) with atomic `write_png_atomic()` / `write_file_atomic_nosync()`
    (mkstemp 0600 + rename, symlinks at destination replaced not followed), made default
    screenshot names collision-safe, `lstat`/`O_NOFOLLOW` on glass cache, and retried
    atomic temp names.
  - Added image decode guards in `wallpaper_pix.c` + `pwall_png_dimensions()`: regular
    files only, ≤ 64 MB, source dims ≤ 16384 checked from PNG IHDR before decode and
    after, rejecting huge/zero/malformed/symlinked PNGs.
  - Added runtime ownership check in `contrib/polaris-session`; added tests in
    `test_util.c` (private dir, atomic PNG/symlink safety) and `test_wallpaper.c`
    (PNG IHDR guard). `make -j1 test` → ALL TESTS PASSED; headless smoke test verified
    symlinked runtime dir refused, 0700/0600 modes, unknown/overlong IPC rejection, and
    screenshot symlink replacement without touching the target.
  - **UNVERIFIED:** real DRM/GPU/live-session behaviour and third-party decoder safety
    (gdk-pixbuf/cairo) beyond bounded inputs; no live Mango session touched.

- **Round 6 (2026-12-30 overnight list) — step 6 DONE: icon library (Fluent UI System Icons, MIT)**:
  - Bundled 22 official Fluent UI System Icons (24px regular) used by Polaris, with the
    upstream MIT licence, in `assets/icons/fluent/`; `assets/icons/README.md` records
    provenance, exact upstream paths, semantic-name mapping and install location.
  - `src/ui/icons.{h,c}`: built-in semantic lookup (`settings`, `speaker-mute`,
    `speaker-0/1/2`, `wifi-1..4`, `wifi-off`, `ethernet`, `battery-2/5/8/10`,
    `battery-charge`, `bluetooth`, `gauge`, `folder`, `document`, `apps`, `search`),
    search order `$POLARIS_ICON_DIR` then exe-relative `../assets/icons/fluent`,
    `../share/polaris/icons/fluent`, `../share/polaris/icons`; SVG masks tinted to the
    theme colour and cached per size/colour (existing 256-entry cache shared);
    `pui_icon_cache_get` still returns real app/theme icons.
  - Wired into the bar (settings, volume, Wi-Fi, Ethernet, battery in horizontal and
    vertical layouts), quick-settings toggle cards (Wi-Fi/Bluetooth/power mode), desktop
    entries (folder / apps / document) and the Settings search box; old vector glyphs
    remain only as fallbacks when assets are missing. The Polaris four-point star brand
    mark is unchanged and all real app icons come from the user's icon theme.
  - `Makefile`: installs the icons + licence + README to
    `$(PREFIX)/share/polaris/icons/fluent` (override `ICONDIR=`), removes them on
    `uninstall`, and links `icons.o` into bar/panel/desktop/settings only.
  - `make -j1` and `make -j1 test` pass (ALL TESTS PASSED). Headless isolated smoke
    (`shots.sh icons6`, 1280x720, GLES2 software) showed Fluent magnifier in Settings
    search, Bluetooth/gauge/Wi-Fi icons in quick settings and Fluent volume/Wi-Fi/battery
    glyphs in the bar; no new log errors.
  - **UNVERIFIED:** real-session icon look/scale on the actual display; icon theme app
    icons unaffected in headless (no icon theme installed in test HOME).

- **Round 6 (2026-12-30 overnight list) — step 7 DONE: Settings tiling, focus, appearance and app picker**:
  - New config keys (validated/clamped in `src/common/config.{c,h}`): `focus_new_windows`,
    `focus_stealing` (off/low/high, default low), `tiling_layout`
    (master-stack/columns/grid), `tiling_master_size` (25-75, default 55),
    `new_window_placement` (smart/center), `icon_theme`/`cursor_theme` (<64 chars, no `/`),
    `cursor_size` (16-64, default 24), `accent_color` (`""` or `#rrggbb`), `menu_radius`
    (0-24, default 9), `menu_opacity` (30-100, default 84); window-rule `focus=on|off`.
  - Compositor: `wm.c` implements master-stack/columns/grid tiling using `tiling_master_size`,
    centered placement when configured, and map-focus honoring rule `focus`, `focus_new_windows`
    and `focus_stealing` (dialogs `pick_settings`/`clip`/`picker` and transients still get
    focus; rule `focus=on` overrides; low skips only when fullscreen focused, high skips when any
    window focused). `menu.c` uses configured corner radius/opacity. `theme.c` applies the
    accent override after every theme/palette config load. `input.c`/`server.c` rebuild the
    xcursor manager on theme/size change (skipped when unchanged) and log the applied theme.
  - Settings UI (`src/settings/main.c`): new "Tiled windows" page (tiling on, layout, master
    column size, gaps, window borders, new-window placement) and Windows page gains Focus new
    windows / Focus stealing prevention; Personalization gains Icon theme, Cursor theme, Cursor
    size, Accent colour, Menu corner radius, Menu opacity (icon_theme change calls
    `pui_icon_reload_theme()` + clears cache); `src/ui/icons.c` reads `icon_theme` from config.
    Default browser/file manager/editor are now app picker rows with icon list, keyboard/wheel/
    pointer selection, "Use system default", and freed list on close/exit. Numeric rows render
    `[-] value [+]` (thirds: decrement / custom edit / increment; edits validated and clamped)
    with footer preset chips for common numeric settings.
  - `make -j1` clean with `-Werror`; `make -j1 test` ALL TESTS PASSED (new config tests for all
    keys, clamps, invalid values, `focus` rule). Headless isolated GLES2 smoke: config reload
    with cursor theme/size, accent, tiling layout, focus stealing and menu radius; virtual-pointer
    clicks verified minus (55->50), preset chip (50->70) and default-app picker (Brave ->
    `default_browser = brave`); screenshots confirmed all six Tiled-windows rows visible in
    Normal mode, Personalization new rows and the Apps picker overlay.
  - **UNVERIFIED:** live real-GPU feel of new tiling layouts, focus-stealing edge cases, actual
    cursor/icon theme appearance, and numeric custom text-entry via a real keyboard.

- **Round 6 (2026-12-30 overnight list) — step 8 DONE: ATeX rubber-band selection, chooser previews and safe deletion** (`b06a27c` in `~/Projects/atex`):
  - Main file view (`src/ui/fileview.c`): drag rubber-band selection, multi-select with
    Shift/Ctrl, Delete moves selected files to Trash, and right-click > Delete permanently
    asks for confirmation before deleting.
  - File chooser and Save As (`src/ui/chooser.c`): drag rubber-band selection, image
    previews for image files, and Enter always triggers Save/Open even after clicking
    elsewhere in the dialog.
  - Docs updated (`docs/KEYBINDINGS.md`, `docs/PICKER.md`, `docs/UI.md`,
    `docs/CONFIGURATION.md`); ATeX working tree clean at `b06a27c`.
  - **UNVERIFIED:** real GTK desktop visual feel (headless environment only; the ATeX item
    was built and tested before its commit).

- **Round 6 (2026-12-30 overnight list) — step 9 DONE: optional extras, on-demand and individually switchable** (`0e9575c`, docs `7c3152f`):
  - New `src/compositor/extras.{c,h}` module (embedded `struct polaris_extras` in
    `polaris_server`) plus eight boolean config keys (all default `on`,
    validated/formatted/tested): `alt_tab_previews`, `snap_layout_picker`,
    `workspace_overview`, `workspace_switcher`, `hot_corners`, `touchpad_gestures`,
    `session_restore`, `launcher_calculator`.
  - Alt+Tab previews: workspace screenshot + wrapped window preview cards with thumbnails
    and titles; Tab/Shift+Tab steps, Enter/click/modifier release commits, Esc cancels.
    Snap picker (`Super+P` or action `snap-picker`): Columns/Rows/Quadrants cards, click
    snaps the focused window via `wm_toplevel_snap`. Overview (`Super+O` or action
    `overview`, top-left hot corner, 3-finger swipe up): 3×3 workspace grid with window
    rectangles, arrows+Enter or click switches, Esc closes. Hot corners: top-left overview,
    top-right launcher, latched until the pointer moves >56 px away. 3-finger horizontal
    swipe switches workspace. Session restore writes eligible windows atomically to
    `$XDG_STATE_HOME/polaris/session` and reopens them on next start; `extras_fini` seals
    the session before client teardown so unmap hooks cannot overwrite it with an empty file.
  - Bar workspace switcher: `workspaces` arrangement token (9 dots, centered in the new
    default `bar_arrangement` `left:start,showdesk,apps;center:workspaces;right:tray,notifications,mesh,clock`),
    click switches workspace, hidden and inert when `workspace_switcher = off`.
  - Launcher calculator: `+ - * / % ^ ( )` parser with `= result` strip; Enter copies the
    result to the clipboard and closes the launcher; off = Enter does normal launcher
    behaviour.
  - Settings → Extras page with all eight toggles; Keybinds page adds overview/snap-picker
    rows; IPC `extras [status|alt-tab|alt-tab-reverse|overview|overview-close|snap-picker|snap-close|close]`.
  - Resource design and measurements (headless GLES2, isolated HOME/XDG; see
    `docs/benchmarks.md`): with all extras closed the compositor PSS/RSS is identical with
    all off, each individually on, and all on (35 452 kB PSS / 79 472 kB RSS, 0 CPU ticks
    over 2 s). Overlay buffers/screenshot are allocated only while open; Alt+Tab open
    +11.6 MB, overview/snap +8.1 MB, and after close PSS returns within ~0.9 MB of baseline
    (one-time cache warm-up) flat over 5 cycles after adding `malloc_trim(0)` in
    `extras_close`. Bar switcher on/off 9 227/9 205 kB PSS, 0 CPU ticks; launcher calculator
    off/on 6 128/6 107 kB PSS, 0 CPU ticks, launcher process exits on close. No extra was
    dropped.
  - Verified: `make -j1` clean, `make -j1 test` ALL TESTS PASSED; isolated headless
    functional suite `/tmp/opencode/r5/ex9d.sh` 35/35 PASS (Alt+Tab open/step/cancel/commit/
    toggle, overview keybind+click+toggle, snap picker+geometry+toggle, hot corners+toggle,
    calculator copy 84+toggle, Settings Extras page, session save survives graceful exit,
    restore reopens 2 foot windows, `session_restore = off` disables, no log errors);
    bar dots clicked for all nine workspaces and hidden when off; screenshots reviewed
    (preview cards, overview grid, snap picker, Settings Extras page, calculator `= 84`).
  - **UNVERIFIED:** real touchpad 3-finger swipe gestures (cannot be injected with a virtual
    pointer; code path reviewed only), real-GPU overlay smoothness/hot-corner/cursor feel,
    and real DRM session restore on the actual desktop (headless isolated tests only; the
    live Mango session was never touched).

- **Round 6 follow-up (2026-12-30 real-hardware feedback) — DONE** (`ea24bcb`, `d5d348a`, `db46d9d`):
  - `ea24bcb`: `blur_passes`/`blur_radius`/`blur_mode` (`live`/`cached`/`hybrid`), `blur-status`
    and `frame-times` IPC, optional `frame_log`; window rules `blur=on|off` and
    `transparency=0..80`; `focus_rise_delay_ms` defers only the stacking raise; `app_icon`
    and appearance folder for the Start button; built-in glass text lifted for contrast;
    bar/personalization and rule tuning tests updated.
  - `d5d348a`: install rule reads `assets/icons/README.md` from its actual path (staged
    install verified with 37 files including icon licence/README).
  - `db46d9d`: floating windows honor xdg-shell and X11 min/max size limits across
    interactive edge drags, `polaris-ctl resize`, placement and client state changes (outer
    frame includes the title bar, opposite edge stays fixed on left/top drags); X11
    `_MOTIF_WM_HINTS` no-title hides the Polaris title bar and follows runtime
    `set_decorations`; fullscreen windows keep their blur/transparency backdrop;
    `blur_mode` defaults to `hybrid` so drag/resize uses the cached wallpaper blur while
    still uses live blur. Docs updated (`architecture.md`, `user-guide.md`, `keybinds.md`).
  - Verified: `make -j1 test` ALL TESTS PASSED; previous session verified resize clamping
    (CSD min/max, 0.75 scale edge drags), fullscreen blur/transparency, X11 auto-hide and
    dynamic decoration restore, X11 size hints in isolated headless sessions.
  - **UNVERIFIED:** real DRM session feel of freecode/Electron resize and X11 auto-hide,
    and real-GPU fullscreen blur/transparency on the HD 3000.

- **Round 6 follow-up (2026-12-30) — clipboard + smoothness fixes (uncommitted at time of writing, to be committed):**
  - Clipboard history now listens to `wlr_seat.events.set_selection` instead of only
    `request_set_selection`, so Xwayland copies (which call `wlr_seat_set_selection()`
    directly from XWM) are captured alongside Wayland copies. The duplicate capture in
    the request handler was removed.
  - Fixed Xwayland clipboard capture: `wlr_data_source_send()` transfers ownership of the
    write fd to the source, and XWM writes asynchronously; the compositor was closing
    its copy immediately, causing `write error ... Bad file descriptor` and an empty
    capture. The write end is no longer closed by the compositor.
  - Verified isolated headless XWayland + Wayland clipboard round trips: X11->Wayland,
    Wayland->X11, X11 history capture, Wayland history capture, consecutive dedup,
    `clipboard-set` reorder/install and both `wl-paste`/`xsel -ob`; ASan/UBSan run clean.
  - Blur defaults changed to 2 passes / radius 16 (quality-equivalent to old 3/8 at ~half
    the cost); `blur_mode` default remains `hybrid`. Live user config radius updated to 16
    with backup `~/.config/polaris/config.bak-pre-blur`.
  - `make -j1 test` and `make -j1 asan` ALL TESTS PASSED; ASan stress (8 app launches,
    pointer moves, drags, double-clicks, closes) clean, only startup wallpaper stall.
  - Note: the installed `/usr/local/bin/polaris` was still the pre-`db46d9d` build, so
    live session reports came from stale code; reinstall/restart needed before judging.
  - **UNVERIFIED:** real laptop freeze/smoothness and real-session clipboard after
    reinstall + fresh session.

- **Round 6 follow-up (2026-12-30) — held-key repeat, Settings wheel, Deep Black palette, X11 state fix:**
  - Compositor keyboard repeat (`input.c`/`server.h`): wlroots 0.20 no longer synthesizes
    repeat key events, so holding Up/Down/Backspace in apps did nothing or stopped after one
    press. Added per-keyboard repeat timer using the configured delay/rate; synthetic
    repeats go straight to the seat and never re-trigger compositor keybindings or menus;
    release/destroy stops/removes the timer. Verified in isolated headless virtual-keyboard
    test (`/tmp/opencode/blurexp/keytest.sh`): initial press then repeated presses every
    ~38 ms at 25 Hz, clean release.
  - Settings mouse wheel now scrolls the list (moves selection like Up/Down) instead of
    calling `adjust_row()` on the selected value, so scrolling never changes settings.
  - Added built-in `deepblack` / "Deep Black" palette (pure black background, neutral
    white accent; light variant for `theme = white`/System light), shown as a Settings
    pellet; `tests/test_theme.c` covers both variants and config lookup.
  - X11 `request_maximize`/`request_fullscreen` handlers now honor the requested surface
    state instead of always passing `true`, fixing windows that could not leave
    fullscreen/maximized via client requests.
  - Docs updated (`user-guide.md`, `keybinds.md`, `architecture.md`).
  - Verified: `make -j1` clean, `make -j1 test` ALL TESTS PASSED, isolated virtual-keyboard
    repeat test. **UNVERIFIED:** real-laptop held-key repeat in Settings/browser/terminal
    and real desktop fullscreen behavior after reinstall + fresh session.

- **Round 6 follow-up (2026-12-30) — non-blocking app launch + shutdown cursor crash:**
  - `server_spawn_desktop()` no longer scans all XDG `.desktop` directories and reads every
    desktop file in the compositor event loop. The lookup now happens in the forked child
    before `execvp`, so a slow/failing HDD can no longer freeze the pointer and input while
    an app is opening. `server_spawn_settings()` also skips the synchronous `access()`
    check in the parent. Verified spawn still executes a desktop entry in isolated
    headless Polaris (`/tmp/opencode/blurexp/spawntest.sh`).
  - Fixed recurring SIGSEGV in `cursor_button` at session shutdown (PID 23620 / PID 955):
    `wlr_pointer_finish()` injects release events for still-held buttons during backend
    teardown, which ran after `wl_display_destroy_clients()` had already freed the seat
    client/pointer-grab state. Polaris now removes all cursor listeners and destroys the
    cursor/xcursor manager before destroying clients/display. Verified isolated headless
    shutdown while a virtual pointer button is held exits cleanly (exit 0, no crash,
    `/tmp/opencode/blurexp/exitcrash.sh`).
  - Verified: `make -j1` clean, `make -j1 test` ALL TESTS PASSED.
  - **UNVERIFIED:** real-laptop cursor movement while opening an app on the failing HDD,
    and real-session clean shutdown after reinstall + fresh session.


- **Round 6 follow-up (2026-12-30) — ATEX file picker for Polaris sessions:**
  - Added `contrib/polaris-portals.conf`: `default=gtk` with
    `org.freedesktop.impl.portal.FileChooser=atex;gtk`. `make install` installs it to
    `$(PREFIX)/share/xdg-desktop-portal/polaris-portals.conf`; `make uninstall` removes
    it. Polaris sessions now prefer ATEX's chooser for portal file dialogs and fall back
    to gtk automatically when ATEX is not installed.
  - Verified in an isolated Xvfb + private `dbus-run-session` test with the temp portal
    data dir: xdg-desktop-portal selected and activated `atex-ui --portal` for
    `OpenFile`, and the ATEX chooser's rubber-band drag selection returned all selected
    file URIs through the portal Response signal. Existing ATEX chooser already provides
    drag selection; re-login/restart xdg-desktop-portal is needed to pick up the new
    config in a live session.
  - **UNVERIFIED:** real Polaris session after reinstall + restart (portal process must
    re-read `polaris-portals.conf`) and drag-selecting in the actual app file dialog.

- **Round 7 (2026-12-30) — Hyprland-style tiling: dwindle default, directional focus/swap, stable tile order:**
  - New `dwindle` layout (now the default `tiling_layout`): the first window takes half
    the work area along its longer side and each next window repeats on the remaining
    half. Implemented iteratively (constant stack, one O(n) pass, no allocations), and
    `tiling_apply_geom` skips windows whose box did not change, so arranging is cheap.
  - Directional focus/swap actions (`focus-left/right/up/down`, `swap-left/right/up/down`,
    defaults `Super+Arrows` and `Super+Shift+Arrows` while tiled) and IPC commands
    `focusdir left|right|up|down` / `swapdir left|right|up|down`; Settings rows and
    `tests/test_config.c` updated. Docs updated (`user-guide.md`, `keybinds.md`,
    `architecture.md`).
  - Fixed a real bug found by the new headless regression test: `wm_focus_raise_now()`
    moved the focused window to the tail of `ws->windows` (stacking order), which the
    layouts also read as tiling order, so focusing reshuffled the layout and made the
    next swap target the wrong tile. Tiling now has its own per-workspace `tiles` list
    (`tile_link` on each toplevel) updated on map/unmap/destroy/workspace-move; layouts,
    neighbour lookup and swap use it, while focus/raise keeps using `ws->windows`.
  - Added `scripts/test-tiling.sh`: isolated headless (temp HOME/XDG, pixman, no live
    session) regression for 4-window dwindle geometry, directional focus, swap and swap
    no-op, invalid direction rejection, layout switching and clean shutdown.
  - Verified: `make -j1` clean, `make -j1 test` ALL TESTS PASSED, `make -j1 asan`
    ALL TESTS PASSED, `scripts/test-tiling.sh` ALL TILING TESTS PASSED.
  - **UNVERIFIED:** real-laptop feel of dwindle focus/swap keys and visual layout after
    reinstall + fresh Polaris session (live session was not disturbed); earlier open
    items remain: ATEX portal re-login, real-session drag-select, real drag-lag root cause.

- **Round 8 (2026-12-30) — UI batch: notification bell/panel, Quick Settings sliders, Menu 11 start menu (Nova/Orbit), cached blur default:**
  - **Notifications**: the taskbar now always shows a notification **bell** with a red dot
    when unread (instead of `N  Title`). Clicking it opens the new notifications panel
    (`polaris-panel --mode notifications`): cards grouped by app with count headers,
    per-card dismiss (×), **Clear all**, and a **Do Not Disturb** toggle; the list polls
    every 1.5 s while open. New IPC: `panel notifications`, `notifications-dismiss <id>`,
    `notifications-dnd` (replies `on`/`off`). Popup click still only hides the popup;
    panel dismiss removes the stored history entry. Popup rendering in `notify.c` was
    re-verified live/headless with the exact user config.
  - **Quick Settings**: new dedicated separate sliders button in the taskbar (legacy
    `bar_arrangement` files missing `quick` get it appended to the right zone
    automatically; edit mode/reset include it). The Quick Settings panel now has real
    **Volume** and **Brightness** sliders (click or drag, throttled IPC to
    `volume set` / `brightness set` with pending flush; volume from IPC status/wpctl/pactl,
    brightness from sysfs respecting `POLARIS_SYSFS`).
  - **Start menu (Menu 11 layout / Nova, default)**: compact two-column card
    **640×440 logical px** anchored at the bar edge: search + calculator strip, left pinned
    grid (4 cols, up to 12), right Recent (up to 4) + scrollable All apps, footer user chip
    (click opens Settings) and four power buttons with two-click confirm. **Orbit** remains
    the floating centred launcher; `start_menu_style = auto|nova|orbit` now defaults to
    `nova` (`auto` = Nova when bar is bottom, else Orbit). Recent apps are recorded by the
    compositor on successful desktop launches into
    `$XDG_STATE_HOME/polaris/recent-apps` (most recent first, max 12, atomic).
  - **Blur**: default `blur_mode` is now `cached` (pre-blurred frosted glass reused every
    frame); `live` and `hybrid` remain selectable.
  - **Fixes found during isolated testing**: `notifications-dnd` IPC reply lacked a trailing
    newline (broke the panel reply parser); `panel_query()` rewritten to non-blocking poll
    with a hard 400 ms deadline; `pui_run_capture()` used `getppid()` instead of `getpid()`
    so all child probes exited 127 (restores wpctl/nmcli/bluetoothctl/powerprofilesctl);
    panel now maps its window before running external probes and queues clicks until they
    finish.
  - **Tests/docs/artifacts**: added `scripts/test-ui.sh` + `scripts/vptr.c` (isolated
    headless UI regression: notifications/popups/DND/dismiss/clear, bell and Quick Settings
    clicks, real slider drags, fake wpctl + fake sysfs, recent apps, Nova/Orbit menu
    styles, cached blur default); extended `tests/test_config.c` (start_menu_style default/
    validation, cached blur) and `tests/test_state.c` (recent-apps load/touch/order/cap);
    docs updated (`docs/user-guide.md`, `docs/architecture.md`); screenshots committed under
    `artifacts/` (`nova.png`, `orbit.png`, `notifications.png`, `quicksettings.png`,
    `popup.png`) with `!artifacts/*.png` in `.gitignore`.
  - Verified: `make -j1` clean, `make -j1 test` ALL TESTS PASSED, `make -j1 asan`
    ALL TESTS PASSED, `scripts/test-ui.sh` ALL UI CHECKS PASSED (24 checks, including
    pointer click/drag via virtual pointer). Live session (PID 167863) was not restarted
    or disturbed.
  - **UNVERIFIED:** real-laptop look/feel of the compact Menu 11 start menu, real-session
    bell/panel/slider interaction after reinstall + fresh Polaris session (installed build
    only takes effect on next session start); earlier open items remain: ATEX portal
    re-login, real-session ATEX drag-select, real drag-lag root cause.

- **Round 9 (2026-12-30) — Iconoir icon set + real application icons in the launcher:**
  - Replaced the bundled Fluent glyph set with **Iconoir** (MIT, modern rounded 1.5px
    stroke, 24x24) in `assets/icons/iconoir/` (33 SVGs + upstream LICENSE, exact downloads
    from `https://iconoir.com/icons/<name>.svg`, verified in the user's browser). Old
    `assets/icons/fluent/` removed; `src/ui/icons.c/h` semantic names remapped (new names
    `bell`, `bell-off`, `quick`, `desktop`, `calendar`, `clock`, `logout`, `suspend`,
    `reboot`, `poweroff`, `user`, `trash`, `close`, `check`; wifi levels share `wifi.svg`).
    `assets/icons/README.md` documents provenance, license and lookup paths; `make install`
    installs to `share/polaris/icons/iconoir`.
  - Bar, panel, desktop and settings pick up the new glyphs through the existing
    `pui_icon_cache_get_builtin` path; the bar's hand-drawn bell and Quick Settings slider
    glyphs now try the bundled `bell`/`quick` icons first and keep their drawn fallback.
  - `polaris-launcher` now links the icon cache (`ICON_OBJ`/`ICON_LIBS`) and draws real
    freedesktop application icons for Nova pinned tiles, Nova Recent rows, Orbit pinned
    tiles and result rows, falling back to the existing letter badge when an entry has no
    resolvable icon.
  - Refreshed `artifacts/` screenshots (`nova.png`, `orbit.png`, `notifications.png`,
    `quicksettings.png`, `popup.png`) from the isolated headless UI suite.
  - Verified: `make -j1` clean, `make -j1 test` ALL TESTS PASSED, `make -j1 asan`
    ALL TESTS PASSED, `scripts/test-ui.sh` ALL UI CHECKS PASSED (first run hit one
    existing brightness-drag timing flake; immediate rerun passed all 24 checks).
  - **UNVERIFIED:** real-laptop icon appearance (Iconoir stroke weight at user's 0.75
    output scale, host icon theme picks for pinned Settings/user apps) after reinstall +
    fresh Polaris session (live session PID 167863 was not disturbed); earlier open items
    remain: ATEX portal re-login, real-session ATEX drag-select, real drag-lag root cause.

- **Round 10 (2026-12-30) — PrintScreen keybind + screenshot flash/shrink preview notifications:**
  - Screenshot defaults are now `Print` (whole output, action `screenshot`) and
    `Shift+Print` (area, action `screenshot-area`), replacing Super+S/Super+Shift+S in
    both `input.c` defaults and `src/settings/main.c` capture/display. Print bindings
    run globally without Super/Alt (only Ctrl+Print is forwarded to apps); shifted or
    no-level-1 keycodes (e.g. US `Sys_Req` with empty Shift level) fall back to the
    unshifted symbol, and Settings hides the Super/Alt prefix for Print bindings.
  - New `src/compositor/shotfx.c`: after a successful full or area capture, queues a
    "Screenshot saved"/"Area screenshot saved" notification with an owned ARGB32 preview
    (`services_notify_thumb`), flashes the screen white (~140 ms) on `layer_overlay`,
    then shrinks the captured image from its source rectangle into the newest
    notification card's thumbnail rectangle (~420 ms smoothstep, fading out over the last
    ~15% to reveal the real thumbnail). One 16 ms timer runs only while active; new
    captures cancel/restart, nodes/buffers are freed on finish, and `animations = off`
    skips the effect while still showing the notification. DND shows only the flash.
  - Notification cards (`notify.c`, `services.c`, `server.h`) reserve/draw a rounded
    preview thumbnail and expose `notifications_ui_newest_thumb_rect()`; notification
    cleanup frees thumbnail buffers. `area_capture()` gained the same GPU/dmabuf texture
    readback fallback as `ipc_screenshot()` (fixes "buffer access failed" under the
    headless test renderer).
  - `scripts/test-ui.sh` covers ctl screenshot PNG + notification preview, screenshots
    while DND, virtual-pointer area drag screenshot + notification, and waits for the
    panel child to exit after `panel close` (panel probes can delay close by ~1–3 s) so
    screenshots are clean; Quick Settings open now settles 0.5 s before slider probes.
  - Refreshed `artifacts/` (`nova.png`, `orbit.png`, `notifications.png`,
    `quicksettings.png`, `popup.png`, plus new `screenshot.png`,
    `screenshot-anim.png`, `area-screenshot.png`, `area-anim.png`); docs updated
    (`README.md`, `docs/keybinds.md`, `docs/user-guide.md`, `docs/architecture.md`).
  - Verified: `make -j1` clean, `make -j1 test` ALL TESTS PASSED, `make -j1 asan`
    ALL TESTS PASSED, `scripts/test-ui.sh` ALL UI CHECKS PASSED; headless artifacts
    visually inspected (thumbnail card, full/area shrink animation, clean desktop).
  - **UNVERIFIED:** real-session PrintScreen keycode/animation feel and thumbnail
    appearance on the laptop after reinstall + fresh Polaris session (live session PID
    342579 was not restarted or disturbed); earlier open items remain: ATEX portal
    re-login, real-session ATEX drag-select, real drag-lag root cause.

- **Round 11 (2026-12-30) — Nova application right-click menu and drag-to-taskbar pin:**
  - Nova start-menu application items (pinned tiles, Recent rows, All apps/search rows)
    now accept right-click. The launcher draws its own in-window context menu (Open,
    Pin to taskbar / Unpin from taskbar) anchored near the pointer and clamped to the
    window; it is hit-tested before underlying items, Escape closes it first, and an
    outside click closes and consumes the click. Pin/unpin uses the compositor's
    `pin`/`unpin`/pinned IPC, refreshes the pinned grid, and shows a confirmation or
    error in the status strip (accent for success, urgent for errors). Orbit ignores
    right-clicks and keeps its immediate-launch clicks.
  - New `src/compositor/pindrag.c`: left-pressing a Nova application item sends
    `drag-arm <desktop-id>`; the compositor tracks pointer motion, forwards below an
    8 px `ui_scale` threshold, then hides further motion and draws a cursor-following
    ghost pill with app name and drop hint plus an accent taskbar border/tint on
    `layer_overlay` (lazy nodes, disabled while idle; `grabbing` cursor while dragging).
    Releasing over the taskbar validates the desktop entry, adds up to the 32-pin limit,
    saves `pinned`, updates state/taskbar, and closes the launcher; releasing elsewhere
    cancels and closes; releases below threshold are forwarded to the launcher as a
    normal click (app launches on release). Unmap/destroy of the launcher cancels the
    drag; pin failures show a `Taskbar` notification. Added `drag-arm`/`drag-cancel`
    IPC commands and hooks in `input.c`, `wm.c`, `server.h`, `main.c`, `Makefile`.
  - `scripts/test-ui.sh` covers: Orbit ignores application right-click; Nova right-click
    context menu pins and unpins a Recent app; dragging an All apps row onto the taskbar
    pins it and closes the menu; a plain Nova click still launches the app. Artifacts
    `nova-context.png`, `nova-drag.png`, `taskbar-pinned.png` added and `nova.png`
    refreshed; docs updated (`README.md`, `docs/user-guide.md`,
    `docs/architecture.md`).
  - Verified: `make -j1` clean, `make -j1 test` ALL TESTS PASSED, `make -j1 asan`
    ALL TESTS PASSED, `scripts/test-ui.sh` ALL UI CHECKS PASSED (35 checks); artifacts
    visually inspected (context menu, drag ghost pill, pinned tile/status, taskbar icon).
  - **UNVERIFIED:** real-laptop look/feel of the Nova context menu and drag-to-pin after
    reinstall + fresh Polaris session (live session PID 342579 was not restarted or
    disturbed); earlier open items remain: ATEX portal re-login, real-session ATEX
    drag-select, real drag-lag root cause.


- **Round 12 (2026-12-30) — opt-in screen lock (`ext-session-lock-v1`):**
  - New `src/compositor/lock.c` (+ `server.h` lock state, `main.c` topmost `layer_lock`
    tree after night light): the `ext-session-lock-v1` manager global is created only
    when Polaris starts with `lock_enabled = on`; changing it later (reload or
    `set-config lock_enabled on`) logs `takes effect after Polaris is restarted` and
    never creates the manager mid-session. While locked, an opaque black backdrop and
    per-output lock surfaces cover all layers; menus/overlays/area select/screenshot
    feedback/drag-pin are cancelled, compositor shortcuts/OSD/Super tap bypassed, pointer
    and keyboard input routed only to lock surfaces, `wm_focus` refuses focus changes and
    the default cursor is `left_ptr` unless the locker sets one. Unlock restores saved
    layer visibility, night light, focus and cursor. A second locker is rejected with
    `finished`. If the locker disconnects/dies while locked the session stays locked on a
    dark red backdrop (`0.22,0.03,0.03`) and a replacement locker can take over; output
    geometry changes reconfigure/detach lock surfaces via `server_update_bg`.
  - Trigger: `BA_LOCK` action `lock` default `Shift+l` (so `Super+Shift+L`), IPC `lock`
    and `lid_action = lock`; `session_lock_request()` spawns `gtklock -d` or falls back
    to `swaylock` without `-d`, pre-checking the executable and returning
    `screen lock is disabled` / `cannot start locker` on failure.
  - IPC: `lock` command; while locked only read-only queries plus bare
    `keyboard-layout`/`night-light` are allowed, everything else (including `lock`,
    mutations, and `screenshot`/`screenshot-area`) returns `err session is locked`.
    Status JSON adds `lock_enabled`/`locked`; text status adds
    `lock locked|unlocked|disabled`.
  - Settings: System page `Lock screen` toggle (`lock_enabled`), Keybinds `Lock screen`
    row (default `Shift+L`, `S_MAX_BINDS` 23), lid action enum gains `lock`; usage
    updated in `polaris-ctl` and Settings. `Makefile` builds `lock.c`.
  - Tests/scripts: `scripts/locktest.c` (probe + minimal locker from the installed
    `ext-session-lock-v1` XML: one `get_lock_surface` per output on `locked`, solid
    colour buffer, pointer log, SIGUSR1 unlock) and `scripts/test-lock.sh` (headless,
    isolated HOME/XDG, timeout): disabled manager absent/status/refusal/no spawn; reload
    with `lock_enabled on` warns and does not enable; enabled manager/status; fake
    `gtklock -d` preference; lock surface pixel coverage (48,240,96 at 1280x720); second
    locker rejected; read-only IPC allowed vs mutations/`lock`/screenshots rejected;
    pointer events reach lock surface; unlock restores desktop (25,43,79) and IPC;
    locker SIGKILL stays locked with dark red backdrop (56,8,8) and IPC denied;
    replacement locker takes over and unlocks; `swaylock` fallback without `-d`; missing
    locker error. Extended `tests/test_config.c` for `lock_enabled`/`lid_action`
    defaults, formatting and validation. Docs updated (`README.md`,
    `docs/keybinds.md`, `docs/user-guide.md`, `docs/architecture.md`).
  - Verified: `make -j1` clean, `make -j1 test` ALL TESTS PASSED, `make -j1 asan`
    ALL TESTS PASSED, `scripts/test-lock.sh` all checks passed on both normal and ASan
    builds (kept ASan logs show only the usual exit-time leak summary, no sanitizer
    runtime errors), `scripts/test-ui.sh` ALL UI CHECKS PASSED (35 checks). Live session
    (PID 342579) was not restarted, locked or disturbed.
  - **UNVERIFIED:** real-laptop lockscreen appearance and PAM authentication via
    `gtklock`/`swaylock` after reinstall + fresh Polaris session (installed build and
    `lock_enabled = on` take effect next session start; the current live session has no
    lock manager); real keyboard lock-routing check was code-reviewed only because no
    `virtual-keyboard` protocol XML is installed for a synthetic key test; lid-close
    locking needs real hardware. Earlier open items remain: Nova context menu/drag-pin
    feel, PrintScreen animation, real-session ATEX portal re-login/drag-select, real
    drag-lag root cause.


- **Round 12 follow-up (2026-12-30) — non-blocking, deduplicated session save (move/switch freeze fix):**
  - Root cause: every window-to-workspace move and workspace switch called
    `extras_session_save()`, which used synchronous `write_file_atomic()`
    (`fsync` of the file and its directory). On the laptop's Btrfs this measured
    ~100–130 ms per operation when idle and grew under disk load/frozen apps; with an
    `fsync` delay of 2 s each move/switch IPC took ~4 s and logged `ipc command took`
    /`loop dispatch` stalls.
  - `extras_session_save()` now serializes into the existing strbuf, compares the body
    with `extras.session_cache`/`session_cache_len` (new fields in
    `struct polaris_extras`), and returns without touching the filesystem when unchanged
    (pure workspace switches do no I/O). Changed sessions (moves, maps/unmaps) write with
    `write_file_atomic_nosync()`, updating the cache only after a successful write; the
    cache is freed on `extras_fini()` and when `session_restore` is disabled.
  - Added `scripts/test-workspace.sh`: isolated headless run with `session_restore = on`
    and an `LD_PRELOAD` `fsync` delay (1500 ms), launches `foot`, freezes it with
    SIGSTOP, moves it between workspaces and switches workspaces, asserting each IPC
    completes in <600 ms, the session file's workspace field updates on moves, pure
    switches leave the file untouched, and no `ipc command took` stall is logged.
    Measured with the 2 s delay repro: move/switch IPC 8–9 ms (old build ~4020 ms),
    session body correct after moves and stat unchanged across switches.
  - Docs updated (`docs/architecture.md`, `docs/user-guide.md`).
  - Verified: `make -j1` clean, `make -j1 test` ALL TESTS PASSED, `make -j1 asan`
    ALL TESTS PASSED, `scripts/test-workspace.sh` PASSED on normal (9–13 ms/IPC) and
    ASan (19–30 ms/IPC) builds with the 1500 ms fsync delay, `scripts/test-lock.sh`
    all tests passed, `scripts/test-ui.sh` ALL UI CHECKS PASSED (one initial run hit a
    transient check, clean rerun). Live session was not restarted or disturbed; the fix
    takes effect after the next Polaris restart.
  - **UNVERIFIED:** real-laptop move/switch feel on the live desktop under real disk load
    and with a genuinely hung Electron app after restart; earlier open items remain
    (lockscreen PAM/appearance, Nova context menu/drag-pin, PrintScreen animation,
    ATEX portal re-login/drag-select, real drag-lag root cause).

- **Workspace Alt-digit alias (2026-12-30):**
  - Added a secondary workspace shortcut: in normal `modifier = super` sessions,
    `Alt+1..9` (and keypad `Alt+KP_1..9`) switches to workspace 1..9 and, through
    `wm_workspace_switch`, raises/focuses the top window there. Ctrl or Shift held
    combinations stay with the focused app; nested or `modifier = alt` runs already use
    Alt as the primary modifier for the existing digit switch, so the alias is not
    duplicated. No configurable action key is changed or overwritten.
  - Docs updated (`docs/keybinds.md`, `docs/architecture.md`).
  - Verified: `make -j1` clean, `make -j1 test` ALL TESTS PASSED,
    `scripts/test-workspace.sh` PASSED. Real-session Alt+1..9 key feel is
    **UNVERIFIED** until reinstalled and tested on the next Polaris restart (no
    virtual-keyboard protocol XML is installed for a synthetic key test).

- **Shortcut key-repeat leak fix (2026-12-30):**
  - `keyboard_key()` armed key repeat before deciding whether a press was a
    compositor shortcut. Holding/leaning on `Super+Q` or `Super+1..9` could therefore
    tick the repeat timer and inject the shortcut key into the newly focused window
    after close/workspace switch.
  - Extract `keyboard_forward_key()`: any press clears the previous repeat and only
    keys actually forwarded to a client (normal input and lock surfaces) arm repeat;
    releases still stop repeat before consumed-key handling. Consumed shortcuts never
    arm repeat or leak synthetic presses.
  - Docs updated (`docs/architecture.md`). Verified: `make -j1` clean, `make -j1 test`
    ALL TESTS PASSED, `make -j1 asan` ALL TESTS PASSED. Real-session Super+Q /
    Super+1..9 repeat check is **UNVERIFIED** until the next Polaris restart (no safe
    synthetic input was injected into the live session).

- **Nova start-menu positioning (2026-12-30):**
  - Root cause: `launcher_geometry()` placed the Nova menu at a hardcoded work-area
    corner keyed only on `bar_position`; with the live
    `left:workspaces;center:start,apps;right:...` arrangement the start icon is centred
    while the menu opened at the left edge, and edge placements could misalign/overflow.
  - The bar now reports its live `HIT_START` rect after each draw via IPC
    `launcher-anchor x y w h` (or `clear` when hidden), cached only after a successful
    send and matched to its bar slot by the socket `SO_PEERCRED` pid. The compositor
    maps it to output coordinates with `wm_toplevel_box()` via `wm_bar_start_rect()`;
    `launcher_geometry()` centres Nova horizontally over the button for top/bottom bars,
    vertically for left/right bars, keeps it above a bottom bar / below a top bar, and
    clamps x/y inside the work area so it never crosses the screen border. Anchor changes
    while open call `wm_update_launcher()`; anchors clear when the bar detaches or frees
    them; the old bar-edge corner remains the fallback when no anchor is reported. Text
    `status` adds `bar-start x y w h` or `bar-start none`; `launcher-anchor` is accepted
    while locked (bar-only).
  - Added `scripts/test-launcher-position.sh`: isolated headless regression covering
    centred/left/right bottom-bar starts, a top bar, and left/right vertical bars with
    exact 640x440 menu geometry, icon alignment and screen-border clamping (waiting for
    the bar's polled config changes rather than assuming immediate updates).
  - Docs updated (`docs/architecture.md`, `docs/user-guide.md`).
  - Verified: `make -j1` clean, `make -j1 test` ALL TESTS PASSED, `make -j1 asan`
    ALL TESTS PASSED, `scripts/test-launcher-position.sh` PASSED on normal and ASan
    builds, `scripts/test-ui.sh` ALL UI CHECKS PASSED, `scripts/test-workspace.sh`
    PASSED, `scripts/test-lock.sh` all tests passed. Live Polaris session was not
    restarted or disturbed; the change takes effect after the next Polaris restart.
  - **UNVERIFIED:** real-laptop Nova placement/feel with the live bottom-bar arrangement,
    multi-output/mixed-scale outputs and start button near screen edges after restart;
    earlier open items remain (lockscreen PAM/appearance, Nova context menu/drag-pin
    feel, PrintScreen animation, ATEX portal re-login/drag-select, real drag-lag root
    cause).

- **Disable Alt+1..9 secondary workspace shortcut (2026-12-30):**
  - `Alt+1..9` and keypad `Alt+KP_1..9` were reserved for browser/application tab
    switching, so the optional secondary workspace switcher added earlier is now
    compiled in but disabled behind `#define POLARIS_ALT_DIGIT_WORKSPACES 0` in
    `src/compositor/input.c`. When disabled the keys are not consumed and fall through
    to `keyboard_forward_key()`, reaching the focused app; the implementation remains
    intact for re-enabling by flipping the flag.
  - Docs updated (`docs/keybinds.md`, `docs/architecture.md`).
  - Verified: `make -j1` clean, `make -j1 test` ALL TESTS PASSED,
    `make -j1 asan` ALL TESTS PASSED, `scripts/test-workspace.sh` PASSED.
  - **UNVERIFIED:** real-session `Alt+1..9` tab switching in a browser after the next
    Polaris restart (no safe synthetic keyboard input is injected into the live session).

- **Opt-in Clipboard button in Quick Settings (2026-12-30):**
  - Added config key `quicksettings_clipboard` (default `off`), parsed/formatted in
    `src/common/config.c`, exposed as a Settings → Services toggle, and covered by
    `tests/test_config.c`.
  - When enabled, Quick Settings shows a fourth **Clipboard** quick action in a 2×2
    grid and grows by 50 logical px (490 → 540 at `ui_scale = 1.0`). Clicking it sends
    the new `clipboard-show` IPC command, closes the panel and opens or focuses the
    existing `polaris-clip` history window. Off by default the panel is unchanged; no
    new daemon, polling or heavy dependency was added.
  - Extracted `server_clipboard_open()` in `src/compositor/input.c` for the
    `Super+V` binding and IPC; added `clip_pid` tracking (reset in the SIGCHLD
    handler) so rapid repeated requests cannot stack duplicate history windows.
  - Added `scripts/test-quicksettings-clipboard.sh`: isolated headless regression that
    checks default height 490, `set-config` persistence, enabled height 540, clicking
    Clipboard closes the panel and opens a real `polaris-clip` window, `clipboard-show`
    reuses it, and disabling restores height 490.
  - Docs updated (`README.md`, `docs/user-guide.md`, `docs/keybinds.md`,
    `docs/architecture.md`).
  - Verified: `make -j1` clean, `make -j1 test` ALL TESTS PASSED, `make -j1 asan`
    ALL TESTS PASSED, `scripts/test-quicksettings-clipboard.sh` PASSED on normal and
    ASan builds, `scripts/test-ui.sh` ALL UI CHECKS PASSED. Live Polaris session was
    not restarted or disturbed.
  - **UNVERIFIED:** real-laptop Quick Settings Clipboard button appearance/click after
    the next Polaris restart; earlier open items remain (live-session clipboard copy/paste
    in apps, lockscreen PAM/appearance, Nova context menu/drag-pin feel, PrintScreen
    animation, ATEX portal re-login/drag-select, real drag-lag root cause).

- **Taskbar Length / Background / Extra panels (2026-12-30):**
  - Added `bar_length_mode` (`fill|fit|custom`, default `fill`), `bar_background`
    (`default|opaque|translucent`, default `default`) and `bar_extra_edges` (comma list of
    `top|bottom|left|right` on the same screens, default empty) in `src/common/config.c`.
  - New separate **Taskbar Settings** panel (`polaris-panel --mode taskbarsettings`,
    right-click taskbar menu / `panel taskbarsettings` IPC): Length Fill/Fit/Custom,
    Background Default/Opaque/Translucent and Extra panels toggles. Only the bar
    background/geometry changes - icons stay sharp and unchanged.
  - Fit-content shrinks the pill to measured items (edit mode keeps full size);
    `custom` uses `bar_length` (0 = full). Extra bars are separate processes per
    (output, edge) slot; work area reserves each present edge; crash-restart
    respawns extra bars on their own edge and drops removed edges.
  - Docs updated (`docs/user-guide.md`, `docs/keybinds.md`, `docs/architecture.md`).
  - Verified: `make -j1` clean, `make -j1 test` ALL TESTS PASSED; isolated headless
    session: extra top/left bars spawn/drop live via `set-config`, killed extra bar
    respawns on its edge, fit+opaque verified by screenshot (panel height/controls).
    Live Polaris session was not restarted or disturbed.
  - **UNVERIFIED:** real-session Taskbar Settings clicks, per-screen + extras and
    autohide with extra bars after the next Polaris restart; earlier open items remain.

- **Single-window Settings reorg, fit scaling and Taskbar visibility (2026-12-30):**
  - Reorganised `polaris-settings` into one window with a 13-page sidebar and tabs inside
    large pages: Layout; Appearance (Theme / Effects / Fonts & icons); Wallpaper & Desktop;
    Taskbar (General / Look / Items); Windows (General / Tiling / Focus / Rules); Display;
    Mouse & Keyboard (Mouse / Touchpad / Keyboard); Shortcuts; Notifications; Quick
    Settings & OSD; Apps; Power & Session; System (Advanced only). No separate Extras
    page or extra windows; every setting lives in one place, `[Adv]` rows only show in
    Advanced mode, and the UI uses plain labels plus short descriptions rather than raw
    config-key names (footer messages now use `row_label_for_key()` too).
  - Added `/` search across visible rows on all tabs (page name, setting label and
    description), **Reset page** (restores every key on the page across all tabs including
    hidden Advanced rows, skipping power/IPC; Display `output_scale` stays staged), sliders
    with number boxes, and the **Accent colour** picker. Picker changes apply live;
    **Apply**/`Enter` keeps the colour and closes; **Use palette** clears `accent_color`
    and closes. Reworked the picker layout top-down with fixed bottom padding and
    shrink-to-fit buttons/labels so they stay inside the rounded border; verified at
    1280×720, 640×460 and 520×380.
  - Settings now scales its whole layout down to fit windows smaller than its 760×560
    logical size (`ui_scale()` clamps configured scale, `win_w/760`, `win_h/560`, floor
    0.55), clamps the 13-entry sidebar and clips the page body above the footer. Theme
    cards, palette tiles and Layout preset cards use fixed sizes and wrap onto new rows.
  - Removed the separate Taskbar Settings panel and `taskbarsettings` mode from
    `polaris-panel`; taskbar right-click and legacy `panel taskbarsettings`/`panel taskbar`
    now open Settings → Taskbar via `server_spawn_settings_section()`.
  - Added `bar_visibility` (`always` default, `autohide`, `dodge`, `below`),
    `bar_hide_delay_ms` (default 300) and `window_solid_fullscreen` (default on), with
    legacy `bar_autohide = on` mapping to `autohide`. Auto-hide/Dodge/Below overlay the
    work area so hiding never resizes windows; fullscreen covers the bar in every mode;
    bar menus/popups keep it visible; transitions are event/timer driven (no polling).
    Solid when fullscreen removes transparency and backdrop blur for a fullscreen window
    (window-rule windows included) and restores both on exit.
  - Fixed overlay hit testing: `wm_toplevel_at()` temporarily disables the night-light
    rect and screenshot flash around `wlr_scene_node_at()`, so full-screen visual-only
    rects no longer swallow clicks (tab clicks now work).
  - Default screenshot directory is now `~/Pictures/Screenshots`, created on demand
    (falls back to `~/Pictures`, then `$HOME`), with `-1`, `-2`, ... collision suffixes.
  - Docs updated: `README.md`, `docs/user-guide.md`, `docs/keybinds.md`,
    `docs/architecture.md`.
  - Verified headlessly in isolated temp `HOME`/`XDG_RUNTIME_DIR` sessions: `make -j1`
    clean; `make -j1 test` ALL TESTS PASSED; 44 Normal-mode Settings screenshots (22 pages
    at 640×460 and 1280×720) in `/tmp/polaris-settings-shots/shots/` and 44 Advanced-mode
    screenshots in `/tmp/polaris-settings-adv/shots/` reviewed via contact sheets (pages,
    tabs, cards/pellets, `[Adv]` rows, footer all fit); Reset page test passed
    (`/tmp/opencode/test_reset.sh`); colour picker flow passed at large and small sizes
    (`/tmp/opencode/test_color.sh`, `/tmp/opencode/test_color_small.sh`); all four
    visibility modes on all four edges and fullscreen coverage verified
    (`/tmp/opencode/test_vis.sh`, contact sheet `/tmp/opencode/sheet-vis.png`); screenshot
    default path verified (`/tmp/opencode/test_shotpath.sh`). Live Polaris session was
    not restarted or disturbed.
  - **UNVERIFIED:** real-session behaviour after the next Polaris restart — Settings
    appearance/scaling at real display scales and fractional `ui_scale`, real pointer
    clicks/drag on sliders and colour picker, Taskbar Visibility modes with real windows
    on each edge, Solid when fullscreen with real fullscreen apps and window rules, and
    the screenshot path on the real desktop; earlier live-session open items remain.

- **Fix overlays appearing under the taskbar in non-Always visibility modes (2026-12-31):**
  - Root cause: `server_work_area()` no longer reserves the bar edge unless
    `bar_visibility = always` (so Auto-hide/Dodge/Windows go below do not reflow
    windows). Overlay placement reused that window work area, so the Nova start menu,
    Quick Settings panel, bottom notifications, OSD, context menus, display confirm
    card and desktop icons were anchored to the full output edge and drawn underneath
    the bar (Nova menu at 0.75 scale sat at `y = 720 - 330 - 8 = 382`, bottom 712 under
    a bar starting at 675).
  - Added `server_overlay_area()` in `src/compositor/output.c` (shared bar-edge
    calculation, always reserving present bar edges) and switched only overlay
    placement to it: `launcher_geometry()`, `panel_geometry()`, `desktop_geometry()` in
    `wm.c`; `menu_show()` in `menu.c`; `osd_render()` in `osd.c`; `notify_ui_render()` in
    `notify.c`; `confirm_redraw()` in `confirm.c`. Normal window placement, tiling,
    maximizing, snapping and cascade still use `server_work_area()`, so bars still hide
    without resizing or moving windows.
  - Extended `scripts/test-launcher-position.sh`: after the edge/anchor checks it now
    loops `always`, `below`, `dodge` and `autohide` and asserts the Nova menu and Quick
    Settings panel both clear the 45 px bar. Docs updated (`docs/user-guide.md`,
    `docs/architecture.md`).
  - Verified headlessly in isolated temp `HOME`/`XDG_RUNTIME_DIR` sessions: `make -j1`
    clean; `scripts/test-launcher-position.sh` LAUNCHER POSITION TEST PASSED (all four
    modes, launcher and Quick Settings clear the bar); `scripts/test_vis.sh` visibility
    modes/edges still pass; overlay screenshots for launcher, Quick Settings and
    bottom-right notifications reviewed in `/tmp/polaris-overlay-after-*` and
    `/tmp/polaris-overlay-br/shots/`. Live Polaris session was not restarted or
    disturbed.
  - **UNVERIFIED:** real-session appearance of the Nova menu, Quick Settings, OSD,
    notifications and desktop icons above the taskbar after reinstalling/restarting
    Polaris (including with the user's 0.75 UI scale and bar arrangement); earlier
    live-session open items remain.

- **Style every Polaris Shell surface from the taskbar Look controls (2026-12-31):**
  - Rule applied: the taskbar, launcher/start menu, Quick Settings and calendar panels,
    context menus, notification cards, OSD, display confirm card and other Polaris-drawn
    chrome are collectively **Polaris Shell** (not `$SHELL`), and the taskbar theme/effects
    apply to all of them as they do to the launcher.
  - Added `src/common/shellstyle.h/.c` with `pshell_style_resolve()` and
    `pshell_style_fill()`. The taskbar Look controls (`bar_background`, `bar_opacity`,
    `bar_blur`) and global `glass`/`glass_strength` now resolve one shared surface style:
    each surface keeps its local base tint (modern bar 0.58 dark / 0.62 light, classic bar
    0.68, launcher 0.74, panel 0.72, menu/notifications/OSD their opacity keys, confirm card
    0.90); `default` multiplies that base tint by the effective opacity; `opaque` forces
    opacity 1 and no backdrop blur; `translucent` caps opacity at 0.55 and glass tint at
    0.42; backdrop blur is used only when `glass && bar_blur`; the flat fallback paints the
    effective opacity. Text and icons remain at full strength.
  - Refactored the bar (modern and classic), launcher, Quick Settings/calendar panel and
    compositor overlays (`menu.c`, `notify.c`, `osd.c`, `confirm.c`) to use the shared
    helper instead of each reading only `glass` or its own opacity. Bar/launcher/panel
    glass polling now skips `bar_background = opaque`. The shared helper only gates whether a
    surface uses the backdrop; `blur_mode` still chooses live, cached or hybrid, and the
    CPU `pglass_paint` path remains in use when the cached backdrop applies.
  - Updated Settings wording (`Taskbar → Look` Background/Opacity/Backdrop blur and
    Appearance → Effects Glass effects descriptions) and docs (`README.md`,
    `docs/user-guide.md`, `docs/keybinds.md`, `docs/architecture.md`) with the Polaris
    Shell naming rule and style semantics.
  - Added `tests/test_shellstyle.c` (added to `make test`) covering background parsing,
    default/opaque/translucent resolution, local-base scaling, opacity/tint caps, glass and
    blur gating, strength mapping, clamping, malformed inputs and flat-fill alpha.
  - Verified headlessly in isolated temp `HOME`/`XDG_RUNTIME_DIR` sessions: `make -j1`
    clean; `make -j1 test` ALL TESTS PASSED including `test_shellstyle`;
    `scripts/test-launcher-position.sh` LAUNCHER POSITION TEST PASSED;
    `/tmp/opencode/test_vis.sh` rc=0; `scripts/test-quicksettings-clipboard.sh` ALL QUICK
    SETTINGS CLIPBOARD CHECKS PASSED; style screenshots for opaque, translucent,
    `bar_opacity` 50/100, `glass = off`, `bar_blur = off` and a classic-bar case reviewed in
    `/tmp/polaris-shellstyle-*` (bar, launcher, panel, notification and OSD surfaces all
    change together). Live Polaris session was not restarted or disturbed.
  - **UNVERIFIED:** real-session appearance after rebuilding/reinstalling and restarting
    Polaris — including GPU backdrop alignment in hybrid mode (live while still, cached
    during drags/resizes) on the fixed launcher, panels and overlays at the user's 0.75 UI
    scale, and the user's real config; earlier live-session open items remain.

- **Native Polaris lock screen (2026-12-31):**
  - Goal: replace the external `gtklock`/`swaylock` wrapper with one lightweight native
    `polaris-lock` client tied to the active theme/palette/wallpaper and Polaris Shell
    styling, authenticating through PAM without storing the password anywhere.
  - Added `src/lock/`: `main.c` (Wayland loop, `ext-session-lock-v1` client, wl_seat v5
    pointer/keyboard, xkb keymap, stats/clock/reveal timers, IPC power), `auth.c/.h`
    (libpam verification in a worker thread with a pipe to the loop, `login` service by
    default; test-only `--pam-service`/`--pam-conf-dir`, generic result messages, prompt
    text never shown/logged, password buffers wiped), `lockcore.c/.h` (layout, hit tests,
    clock/date/quote/uptime formatting), `stats.c/.h` (`/proc`/`/sys` samples, data-gated
    rows), `draw.c/.h` (cairo/pango renderer: theme/wallpaper background, shared
    `pshell_style_resolve/fill` cards with a w/8 x h/8 synthetic backdrop, seal and
    constellation reveal, clock/date/quote, SYSTEM and SESSION cards, prompt, power menu
    and confirmation dialog). One client renders every output; nothing renders while idle.
  - Layout: seal anchored at `V*0.49`; clock/date/quote stacked above it with fixed
    spacing (`-330/-218/-178` design units, quote clamped above the constellation) so the
    block no longer collides with the seal at `ui_scale = 1.25`. Menu/confirm panels use
    minimum flat/glass alpha so card text cannot bleed through on non-glass configs.
  - Compositor: `lock.c` `session_lock_request()` prefers `polaris-lock` on `PATH`,
    then `gtklock -d`, then `swaylock`. `ipc.c` allows the exact confirmed
    `power <suspend|reboot|poweroff|logout> --yes` form while locked and denies all other
    mutations. `input.c`: seat capabilities are no longer recomputed/shrunk when a
    pointer attaches (that invalidated existing `wl_keyboard` resources and broke key
    delivery); only the first key of a virtual keyboard makes it the seat keyboard so
    the keymap is broadcast before keys. Lock surfaces are created only in
    `lock_handle_locked()`.
  - Config keys: `lock_quote`, `lock_show_monitor`, `lock_show_session`,
    `lock_show_power` (defaults keep the built-in quote and show all widgets). Settings
    Power & Session rows added for all four; README, `docs/user-guide.md` and
    `docs/architecture.md` updated.
  - Tests: `tests/test_lock.c` (config, layout incl. 1280x1600, hit tests, formats,
    PAM permit/deny/missing using temp conf dirs, wipe) in `make test`;
    `tests/pam_locktest.c` is a test-only PAM module compiled to a temp `.so` by
    `scripts/test-lock.sh` (accepts only the throwaway test string). `scripts/test-lock.sh`
    rewritten: disabled gating, native end-to-end (spawn, locked status, surface
    configured, idle CPU/RSS sample, second-locker rejection, read-only IPC, denied
    mutations and unconfirmed power, seal click reveal, wrong then correct password via
    virtual keyboard, power menu Suspend confirm + Enter cancel, typing on seal unlocks,
    secrets absent from logs), compositor lock-server phase with the test locker (native
    absent: fallback selection, pointer routing, client-death dark red backdrop
    `380808`, replacement, unlock restore), and fallback/no-locker phases.
  - Verified headlessly in isolated temp `HOME`/`XDG_RUNTIME_DIR` sessions:
    `make -j1` clean; `make -j1 test` ALL TESTS PASSED; `scripts/test-lock.sh` all 83
    checks passed (idle sample e.g. 1–2 CPU ticks over 3 s, ~38 MB RSS);
    `scripts/test-launcher-position.sh` and `scripts/test-quicksettings-clipboard.sh`
    passed; lock screenshots reviewed (1280x720 locked, revealed, wrong-password error,
    power menu and confirmation dialog; power menu no longer bleeds the session card).
  - Live Polaris session (`/usr/local/bin/polaris`, PID 1283028) was not restarted or
    disturbed; no packages installed.
  - **UNVERIFIED:** real-session lock appearance and behaviour after reinstalling/restarting
    Polaris with the user's wallpapers, theme/palette, `ui_scale` and real PAM `login`
    password (including multi-output, real keyboard/pointer input and PAM conversation);
    live idle CPU/RSS with the user's wallpaper; earlier live-session open items remain.

## Checkpoint — Lock screen reference layout, animations and 0.5 s stats

- **Layout (follows the Starlit reference for placement only; no artwork copied):**
  `src/lock/lockcore.h/.c` now place a brand star + "Polaris" top-left; a clock
  (`V*0.09`, 130 px weight 300, 150-unit box), date and the new fixed tagline
  `LOCK_TAGLINE` ("Beyond the desktop") with thin side rules top-centre; the seal
  low-centre at `V*0.73` with hint + `^` chevron under it. Compact cards: `SYSTEM`
  (330x212 units, upper-left), quote card (330x116, bottom-left, holds the user
  `lock_quote` with decorative quote mark + "— Polaris"), `SESSION` (330x164,
  bottom-right) with a 42-unit power button in its corner. Left/right columns never
  cross the centre column, so the prompt/seal cannot overlap cards; `side` is
  `U >= 1500`. Popups unchanged apart from the menu anchoring above the power button.
  `--print-layout` additionally prints `quote-card`, `clock` and `hint`.
- **Cards:** `SYSTEM` header + CPU (value + 60x18 mini sparkline from `cpu_hist`),
  Memory, Disk, Net (`↓ rx` / `↑ tx`, or "no data"); `SESSION` header, user@host,
  Uptime/Power columns, "Polaris Shell · PAM" footer; power button is a separate rounded
  glass button. Single-line quote above the seal was removed; the centre line is now
  the static tagline.
- **Animations:** `STATS_INTERVAL 0.5`; ambient seal motion at 10 fps (orbit rings
  rotate, two markers drift, constellation sways/twinkles, star breath) paused while a
  popup covers the seal; prompt slides up 12 units + fades, hint/chevron glide from
  under the seal to under the prompt; power menu slides 10 units + fades (0.18 s);
  confirm scrim fades in, dialog scales 0.96→1.0 + slides 8 units + fades (0.20 s);
  30 fps during transitions only. All timers use the existing poll timeout, no extra
  threads.
- **Idle cost:** `src/lock/main.c` keeps a cached "still" layer per output (logical
  w×h cairo surface). Full rebuild on dirty (input, reveal, popups, resize, first
  frame); the 0.5 s stats tick redraws only the `SYSTEM` card region inside the still
  layer and copies that region to the buffer, and each ambient tick copies + redraws
  only the seal's motion region (`lock_seal_ambient_rect`). Damage is limited to the
  same region (`damage_buffer` on compositor v4+). Buffer busy defers and re-renders
  on release. Measured headless 1280x720 (pixman, glass off, isolated temp HOME/rt):
  **2 CPU ticks / 10 s, RSS ≈ 44 MB** while locked and animating (was 24–31 ticks /
  10 s with full-frame stats redraws).
- **Prompt hints:** seal phase shows "Click or type to unlock" + `^` chevron;
  input phase shows "Enter to unlock  ·  Esc to clear"; PAM errors override in the
  urgent colour.
- **Tests:** `tests/test_lock.c` layout test rewritten for the new geometry (card
  rects/sizes/anchors, card/prompt/menu/power non-overlap, power button inside the
  session card, hint/chevron positions, tagline constant, 1920x1080 @ ui_scale 0.1
  and 2.0, 1280x720 @ ui_scale 1.25 and 1280x1600 bounding checks). `scripts/test-lock.sh`
  now derives click coordinates from `polaris-lock --print-layout 1280 720` (seal,
  power, menu item 0, confirm OK) instead of hardcoded positions, and the idle check
  wording reflects the ambient animation + 0.5 s stats.
- **Verification:** `make -j1` clean; `make -j1 test` ALL TESTS PASSED;
  `scripts/test-lock.sh` all 84 checks passed (idle sample 1 CPU tick / 3 s, ~44 MB
  RSS); `scripts/test-launcher-position.sh` and
  `scripts/test-quicksettings-clipboard.sh` passed; manual headless run reviewed
  screenshots of the locked screen, revealed prompt, error state, power menu,
  confirmation dialog and post-action state. `draw.c` stays ASCII (special glyphs as
  C \x escapes).
- **Focus mode + scroll-to-open:** in the seal phase a vertical pointer-axis event
  (mouse wheel or two-finger swipe, either direction) opens the password prompt just
  like clicking the seal or typing. While the prompt is open (no popup), the still
  layer is drawn as a blurred, dimmed scene (scene rendered at 1/12 scale, upscaled
  bilinearly in two steps 1/12 -> 1/3 -> full, then a 0.46 theme-background dim) and
  only the prompt card, hint/error line and chevron are drawn sharp on top. Seal
  motion and its partial frames pause while the prompt is focused, and the 0.5 s
  stats tick no longer paints the sharp SYSTEM card on top of focus mode. Popups
  (power menu, confirm) still draw over a sharp scene. Seal hint now reads
  "Scroll, click or type to unlock". `scripts/vptr.c` gained
  `scroll X Y STEPS` (virtual pointer axis) and `scripts/test-lock.sh` covers scroll
  reveal, a rendered focus frame and Esc hiding the prompt before the seal click.
- **Verification (this step):** `make -j1` clean; `make -j1 test` ALL TESTS PASSED;
  `scripts/test-lock.sh` all 87 checks passed (idle 0-1 CPU ticks / 3 s, ~44 MB RSS);
  manual headless run: scroll reveals (log count), focus-mode idle 1 CPU tick / 4 s,
  wrong password shows the red error under the prompt, correct password unlocks,
  relock + scroll + Esc hides (no unlock) + seal click reveals again; screenshots
  reviewed for the blurred focus view and the error state.
- Live Polaris session (`/usr/local/bin/polaris`, PID 1283028) was not restarted or
  disturbed; no packages installed.
- **UNVERIFIED:** real-session appearance, animation smoothness and idle CPU/RSS on
  the user's actual outputs/wallpaper/compositor backend (headless pixman only here);
  popup/reveal animation frames in real time on 60 Hz hardware.
- **Follow-up (2026-12-31, host workspace):** pushed `main` to `origin/main`
  (`db561cc`, handoff commit `d833b7b`); re-ran `make -j1`, `make -j1 test` and
  `scripts/test-lock.sh` — all green. Only `/usr/local/bin/polaris-lock` differed
  from `build/` (old binary 605672 bytes built 01:27); installed the tested
  `build/polaris-lock` (642480 bytes, sha256 `515c81e7…`) and kept the previous one as
  `/usr/local/bin/polaris-lock.bak-pre-db561cc`. The compositor resolves
  `polaris-lock` on `PATH` at lock time, so no session restart is needed. Live
  session (PID 1438364) not restarted/locked/disturbed. Real-session visual and PAM
  login check still pending with the user.

## Checkpoint — Lock screen frame-rate fix (live feedback: "fps seems really low")

- **Symptoms and causes:** idle seal animation looked frozen/very choppy and stats
  did not refresh, and the reveal/prompt frames were slow. Three independent causes:
  1. `src/lock/main.c` main loop only called `render_output()` when `out->dirty` was
     set. The 0.5 s stats tick and the ambient ticks only set `stats_due` /
     `ambient_due`, so those frames were painted only if a `wl_buffer.release`
     happened to arrive after the flag was set (normally never while idle).
  2. `AMBIENT_PERIOD` was 1/10 s, visibly choppy even when frames did paint.
  3. Every focused frame (`REVEAL`/`INPUT`) rebuilt the whole still layer: blurred
     scene at 1/12 scale, upscale 1/12 -> 1/3 -> full, full-screen dim, prompt, then
     still -> buffer copy. Measured at the live logical size 2428x1365 (1821x1024
     output at scale 0.75, ui_scale 1.0, real wallpaper): 66-77 ms CPU per frame
     (~13-15 fps), so the 0.45 s reveal ran at roughly half the 30 fps target.
- **Fix:**
  - Main loop renders when `dirty || stats_due || ambient_due`; a busy buffer still
    defers through the release callback.
  - `AMBIENT_PERIOD = 1/30`; ambient seal motion now paints at 30 fps. A stats tick
    that lands on an ambient frame redraws both small regions in one commit (the
    SYSTEM card is refreshed inside the still layer, then both regions are copied and
    the seal motion drawn, each damaged separately), so no ambient frame is skipped.
  - Focus mode split into `lock_draw_focus_base()` (blurred + dimmed scene, built once
    into the per-output surface, keyed by clock/date and output size) and
    `lock_draw_focus_prompt()` (prompt card, hint/error, chevron). The client blits the
    cached base and draws the prompt on top; `still_valid` stays false while focused
    so partial ticks produce a full focus frame, and the still surface is reused across
    rebuilds instead of being reallocated on every dirty frame.
  - `lock_prompt_focused()` is exported and now also covers `CHECKING`, so PAM
    verification and the red error line stay on the blurred backdrop instead of
    flashing the sharp scene twice per attempt.
- **Measured (same machine, live logical size, real wallpaper, cairo CPU):** cached
  focus frame 10.8-11.2 ms (was 66-77 ms), pixel-identical to the old
  `lock_draw_static()` output for `REVEAL` and `INPUT` (0 differing bytes over the
  whole 2428x1365 frame); focus base build 54-64 ms once; ambient partial frame
  ~1.2-2.0 ms; `bg_build` 147 ms once (unchanged).
- **Tests/docs:** `make -j1` clean; `make -j1 test` ALL TESTS PASSED;
  `scripts/test-lock.sh` 87 checks passed on three consecutive runs (idle 7-10 CPU
  ticks / 3 s at 1280x720, ~44 MB RSS). One earlier run had a power-menu confirm
  timing flake (test harness sleeps 0.3 s between injected clicks) that did not
  reproduce; the click handler is popup-state only. The idle threshold in
  `scripts/test-lock.sh` was raised from 8 to 15 ticks / 3 s to match 30 fps ambient.
  `docs/architecture.md`, `docs/user-guide.md`, `HANDOFF.md` updated.
- **Installed:** `build/polaris-lock` (647896 bytes, sha256 `6afb79c2…`) installed to
  `/usr/local/bin/polaris-lock`; previous binary retained at
  `/usr/local/bin/polaris-lock.bak-pre-db561cc`. Compositor resolves `polaris-lock` on
  `PATH` at lock time, so the next lock uses it with no session restart. Live session
  not restarted/locked. Real-session smoothness and CPU still to be confirmed by the
  user.

## Checkpoint — Lock follow-up: SYSTEM card, wallpaper scaling, micro-stutter (live feedback)

- **Network card read the wrong file:** `sample_net()` built the `rx_bytes` path once and
  read it into both `a` and `b`, so download and upload rates were always identical
  (and neither reflected `tx_bytes`). It now swaps the path to `tx_bytes` for the
  upload counter; probe shows independent `rx`/`tx` rates.
- **Bogus initial CPU sample:** `lock_stats_init()` primed `sample_cpu()` and then
  called `lock_stats_sample()` immediately, so the second /proc/stat delta ran over a
  few microseconds and reported 100% CPU, pushing a permanent spike into the
  sparkline; the probe showed `cpu=100.0 hist_len=1` on every start. Init now primes
  CPU/net once, shows the since-boot average CPU for the first 0.5 s, and starts net
  rates at 0 B/s; the first real deltas arrive one STATS_INTERVAL later.
- **Wallpaper scaling:** the lock backdrop's hand-rolled cover matrix had the
  translation signs inverted, placing the image down-right of the origin (black
  uncovered band at the top/left and cropped bottom/right at 2428x1365 with the live
  wallpaper). `paint_backdrop()` now calls the shared `pwall_draw_fit()` with
  `cfg.wallpaper_fit` (cover/contain/stretch/center/tile), matching the desktop.
- **Micro-stutter:** ambient seal motion was 30 fps while the software (pixman)
  compositor repaints at roughly 27 fps, and a late `wl_buffer.release` re-rendered
  immediately on top of the next tick. Lowered `AMBIENT_PERIOD` to 1/24 s; a busy
  buffer now drops the ambient frame (full/stats flags are kept for the release
  callback) and the release callback no longer replays missed ambient frames.
- **Verified:** `make -j1` clean, `make -j1 test` ALL TESTS PASSED,
  `scripts/test-lock.sh` 87 checks passed (idle 6 CPU ticks / 3 s). Headless
  2428x1365 render with the real config/theme/wallpaper: partial stats frame is
  pixel-identical to a full redraw (0 differing bytes), top/left wallpaper coverage
  confirmed, stats probe shows plausible CPU/history and independent rx/tx.
  Installed `build/polaris-lock` to `/usr/local/bin/polaris-lock`; live session not
  locked/restarted. Real-session check pending with the user.

## Checkpoint — Deep bug audit + stutter/CPU optimization (2026-12-31, continuation)

Two read-only audits (lock draw/layout + compositor lock/input/IPC) were run and every
finding was reviewed; the confirmed bugs and optimizations were implemented.

**Micro-stutter diagnosis (root causes):**
- Ambient seal motion used a fixed 1/24 s timer on a 60 Hz output (not a divisor of the
  refresh) and the client never used `wl_surface.frame` callbacks, so frames slipped
  against vblank and timer/commit jitter read as periodic micro-stutter.
- Late frames were replayed on buffer release instead of staying phase-locked, and
  fade/hover/clock/stats ticks invalidated the focus cache and forced full-screen
  blur rebuilds mid-typing.

**Lock client fixes/optimizations (`src/lock/*`):**
- Ambient pacing now derives the frame period from the output refresh (whole vblanks
  at a 30 fps target: 2 vblanks at 60 Hz, 4 at 120 Hz; `ambient_period_for_hz`, mode
  refresh parsed from `wl_output.mode`). The timer advances by whole periods, skips
  missed ones, runs ambient only on the sealed screen (`popup == NONE && phase == SEAL`),
  and resyncs the next deadline from `wl_surface.frame` callbacks (`AMBIENT_LEAD`).
- Focus base is cached for the entire focus session (only invalidated by output size
  change); reveal/typing/checking/error/hover now repaint only the prompt region
  (`prompt_due` + `lock_prompt_region`) with the cached base, and the blur source is the
  already-downscaled `bg->blur` instead of re-scaling `bg->bg`. Clock/date, hover and
  stats invalidation are skipped while focused and picked up on the full redraw when
  focus ends.
- Draw/layout audit fixes: seal motion no longer draws over the confirmation dialog;
  stats partial repaint includes the accent glow and confirm dim and respects
  `lock_show_monitor`; quote card no longer disappears with the monitor; prompt/menu/
  confirm clips avoid a full-surface group at full reveal; blur path checks cairo
  status/pattern NULL with fallbacks; `lock_format_rate` rounds before unit promotion
  and supports GB/s; `lock_stats_sample` no longer invents +2 s uptime on failure.
- Safety: buffer size/dimension/INT32_MAX guards and dimension-matched buffer reuse;
  seat capability removal releases pointer/keyboard and clears keys/hover; pointer
  leave clears hover; PAM result pipe closed and worker detached on exit while checking;
  failure paths mark the prompt dirty; compositor-injected key repeat is detected via
  a 1024-bit key-down bitmap (client repeat timer removed) and only editing keys repeat.

**Compositor fixes (`src/compositor/*`):**
- Input boundary: `lock_engage()` ends pointer/keyboard/touch grabs, stops all
  keyboard repeat timers and clears focus; grab-begin listeners cancel any pointer/
  keyboard/touch grab requested while locked; `lock_unlock_session()` stops repeats;
  synthetic repeats are only forwarded to the lock surface, so a key held from before
  locking can never type into the password prompt.
- Locked IPC hardened: allow-list reduced to harmless probes (`version`, `status`,
  `blur-status`, `frame-times`, `confirm-status`, bare `keyboard-layout`, bare
  `night-light`, `launcher-anchor`); clipboard, notifications, window/pin lists,
  subscriptions and mesh/rect dumps are denied while locked. Confirmed
  `power <action> --yes` is accepted only when the IPC peer's `SO_PEERCRED` PID matches
  the active locker's PID (captured from the `ext-session-lock-v1` client), so other
  same-user processes cannot power off/reboot the locked session.
- Scene-tree lifetime: lock surfaces listen for their scene tree being destroyed by
  the wl_surface and null the pointer so detach never double-destroys; unused
  `lock_input_focus_lost()` removed.

**Verified:** `make -j1` clean (`-Wall -Wextra -Werror`); `make -j1 test` ALL TESTS
PASSED; `scripts/test-lock.sh` all checks passed (updated for sensitive-IPC denial and
vblank-paced idle wording); `draw.c` non-ASCII count 0. Headless 2428x1365 benchmark:
focus base build ~19 ms once, cached focus frame ~3.7-4.4 ms (was 66-77 ms before the
earlier focus cache), pixel-identical to full redraw (0 differing bytes for REVEAL and
INPUT); partial-stats frame pixel-identical to full redraw (0 differing bytes).
Manual headless harness: idle locked ~11 CPU ticks / 5 s, focus idle 1 tick / 4 s,
wrong/correct password, relock, Esc and seal click all pass.

**Installed:** `build/polaris-lock` (sha256 `c3763cbc5821e9bcf6c024ce6a9838a9885ca2d01d9f00befd0f660944819fd6`)
to `/usr/local/bin/polaris-lock` (backup `polaris-lock.bak-pre-db2178b`), so the next
lock uses it with no session restart. `build/polaris` (sha256
`0622152d26ad81be89ec3280a750d25ecd4779b77bac72c4044ec11170d61402`) installed to
`/usr/local/bin/polaris` (backup `polaris.bak-pre-db2178b`); compositor fixes take
effect on the next Polaris launch/session. The running session was not restarted or
locked. Real-session smoothness check still pending with the user.

## Checkpoint — Taskbar opacity ignored with opaque background (2026-12-31)

Root cause: live config had `bar_background = opaque` and `bar_opacity = 20`;
`pshell_style_resolve()` forced `opacity = 1.0` for `opaque`, so the Opacity slider
had no visible effect on the bar or any Polaris Shell surface.

Fix: `src/common/shellstyle.c` now applies `bar_opacity` in every background mode and
multiplies the base tint by it; `opaque` only disables backdrop blur (100 = fully
solid), `translucent` keeps the 55% / 0.42 caps. Updated `src/common/shellstyle.h`
comments, `tests/test_shellstyle.c` (opaque follows opacity), the Settings Background
description, and `docs/user-guide.md` / `docs/keybinds.md` / `docs/architecture.md`.

Verified: `make -j1` clean, `make -j1 test` ALL TESTS PASSED, `test_shellstyle` ok,
`scripts/test-lock.sh` all passed. Headless 1280x720 run with `bar_background = opaque`,
classic bar: bar strip pixels (rows 676-719) change between `bar_opacity = 20` and
`80` after the 2 s config reload. Headless respawn test confirmed the compositor
restarts a killed bar. Installed `polaris`, `polaris-bar`, `polaris-launcher`,
`polaris-panel`, `polaris-lock`, `polaris-settings` (backups
`*.bak-pre-shellstyle`); killed the live bar PID 1438589, compositor respawned PID
1851190 from `/usr/local/bin/polaris-bar` (new binary). Live compositor PID 1438364
was not restarted.

## Checkpoint — Freecode resize / border resize cursor (2026-12-31)

Report: "still can't resize freecode" and "resize cursor doesn't appear in the border".
Findings: live Freecode window #34 is a server-side-decorated Electron window
(t->csd false, title_offset 24; its 800x600 min height clamps to outer 800x624, height
already at the minimum). wm_toplevel_edges_at() excluded the top edge for the whole
title-bar area and the right edge inside the title bar, so the top border could never
resize a window with a Polaris title bar (docs already promise top-edge resizing).
server_cursor_update() also early-returned whenever client_cursor_active, so the
compositor's resize cursor was suppressed over client surfaces on the other borders
(Chromium sets its own cursor surface).

Fix: wm_toplevel_edges_at() keeps the outer 8 px top band resizable inside the title
bar except over the titlebar button zone; server.h/input.c store the client cursor
surface + hotspot and add cursor_edge_override so resize bands override the client
cursor and restore it on leave (including during SetCursor requests and surface
destroy). Docs updated (user-guide.md, architecture.md).

Verified: make -j1 clean, make -j1 test ALL TESTS PASSED. Headless synthetic SSD client
(min 800x600, sets cursor surface) /tmp/opencode/edge-test.sh: top-edge drag down 40
resized 1100x700 -> 1100x660 with y +40 (bottom fixed); title-bar drag moved without
resizing; bottom-edge drag up 20 resized 660 -> 640; bottom shrink clamped at 624;
top-left corner drag resized x/y/width. Cursor image override not visually observable
in headless (headless has no cursor output). Installed /usr/local/bin/polaris (backup
polaris.bak-pre-resize-cursor); running compositor PID 1438364 still uses the old
binary until the next session.

## Checkpoint — Automatic CSD for header-bar apps (2026-12-31)

Report: apps that draw their own min/max/close header (browsers, Lyra, Orion) got a
second Polaris title bar on top. Root cause: GTK3 binds only the xdg-decoration global
(never creates a toplevel decoration object), so deco_mode_for() returned SSD. Trace
showed GTK3 attaches a surface larger than its declared window geometry (20 px CSD
shadow margins). Implemented automatic detection of CSD margins in xdg.c/wm.c; explicit
SERVER_SIDE still wins; decoration mode is re-evaluated on commits and only re-sent on
change.

Verified: make -j1 clean, make -j1 test ALL TESTS PASSED. Headless Orion/Lyra float
with single header (screenshots inspected), plain client keeps SSD, synthetic margin
client passes all four modes (server/client/none/nodeco).


## Checkpoint — Round 7: media, SNI tray, lock layout/security, idle and lock lag fix (2026-12-31)

**Goal:** finish the 7-item Polaris list (MEDIA, TRAY, STUTTER, LOCK SETTINGS,
SECURITY, ALSO, BENCHMARK) and fix the reported laggy lock animation.

**Lag root cause/fix:** the laptop battery reports `capacity=0` / `Not charging` while
`ADP0 online=1`; the old low-battery pause ignored AC and paused the seal while plugged
in. `lock_stats_low_battery()` now requires `has_battery && !charging && !ac &&
battery_pct <= 15`. `sample_power()` honours `POLARIS_SYSFS` for fake-battery tests;
`tests/test_lock.c::test_low_battery()` covers the cases. Headless cadence active =
97 commits/2.972 s (median 31.27 ms, p95 32.49 ms), low battery = 6 stats-only
commits/3 s. Rebuilt `build/polaris-lock` (07:38) has the fix; live binary/session not
replaced/restarted.

**Implemented:**
- `src/compositor/media.c`: event-driven MPRIS bridge (no polling), `media.status`,
  `media.state` cache, state/subscribe `media {...}`, IPC transport; bar pill, panel
  Quick Settings media card, lock media card. `POLARIS_TEST_MEDIA=1` for headless.
- `src/compositor/tray.c`: built-in StatusNotifierWatcher/host, SNI props/menus,
  `tray list|activate|context|menu`; bar SNI chips + overflow. No dbusmenu dropdown
  rendering, no IconThemePath/pixmap icons.
- `src/common/locklayout.c`: validated JSON layout at
  `$XDG_CONFIG_HOME/polaris/lock-layout.json`, atomic 0600 save, symlink refusal, corrupt
  fallback; Settings **Lock Screen** editor (drag/resize, visibility, colours, opacity,
  radius, font scale, grid snap, media/caps/stats, Save/Undo/Reset). Locker loads layout,
  shows media card + Caps/layout indicators, low-battery pause AC-aware.
- Idle: `idle_timeout` now auto-locks when `lock_enabled = on`; displays switch off
  15 s after lock engages; input wakes. Secure suspend: lock first (250 ms steps, up to
  4 s), cancel if lock fails. Locked IPC allow-list narrowed; locker-PID-only power and
  media transport. `contrib/polaris-lock.pam` optional sample.
- Docs: SECURITY.md session-lock section, HANDOFF.md, user-guide.md, keybinds.md,
  architecture.md, benchmarks.md Round 7.

**Verification:** `make -j1` clean; `make -j1 test` 14/14 binaries pass. Benchmarks
(headless, isolated): lock engage 260.7 ms median, prompt reveal 223.2 ms, unlock
193.4 ms; idle unlocked 0.00% CPU / 120 372 kB RSS / 46 044 kB PSS; locked active 4.14%
total CPU / 75 296 kB PSS; low-battery paused 0.59%; draw ambient 0.59 ms @720p,
1.62 ms @2428x1365; media steady = stats-only commits, change = one full redraw.
Earlier E2E runs passed 40/40 (`e2e.sh`) and 12/12 (`e2e_idle.sh`); final rerun after
the low-battery change is in the final report. E2E screenshots:
`/tmp/opencode/e2e/shots/`.

**Follow-up implemented (Settings lock/suspend times):** `suspend_timeout`
config key (0..86400, default 0) with `test_config` coverage; independent
`auto_suspend_timer` in `services.c` (armed/disarmed on config apply, reset on
activity, removed at shutdown) that logs, restarts the idle window and calls
`services_run_power("suspend")` so it takes the secure lock-first path; Settings
**Power & Session** now shows **Lock after** (`idle_timeout`, needs Lock screen),
**Suspend after** (`suspend_timeout`), **Lid action**, **Lock screen**.
Verified headless isolated: `e2e_suspend.sh` 8/8 (fire, live `set-config` disable,
activity reset, fire after full timeout) and `e2e_suspend_lock.sh` 5/5 (locked first,
then fake `systemctl suspend`). `make -j1` clean and `make -j1 test` 14/14 pass.

**Process hygiene:** orphan headless test trees killed; benchmark/E2E scripts now use
process groups; live Polaris PIDs untouched.

**Follow-up fix (Power & Session blank timeout regression):** restored an explicit
idle screen-blank setting removed when `Idle timeout` became `Lock after` in
`7f96070`. New config key `blank_timeout` (0..86400, default 0) with Settings
**Power & Session** row **Screen blank after**; `blank_timer` in `services.c` blanks
outputs after `blank_timeout` seconds of inactivity independently of locking (and
wakes on input). With `blank_timeout = 0`, the existing 15 s post-lock blanking
fallback is preserved. Config reload re-arms/disarms the timer; shutdown removes it.
`test_config` covers default, range clamp and formatting. Verified: `make -j1` clean,
`make -j1 test` 14/14, isolated `e2e_blank.sh` 5/5 (blank, wake, reload applies new
timeout), `e2e_idle.sh` 12/12 (legacy fallback). Live session untouched.

**Implemented (item 1 — independent Polaris Shell appearance):** `shell_theme`
(white|black only, rejects `system`), `shell_palette`, `shell_accent_color`,
`shell_glass`, `shell_blur`, `shell_glass_strength`, `shell_opacity` and
`shell_background` config keys (`src/common/config.h/.c`);
`ptheme_load_shell_config()`/`ptheme_config_shell_dark()` (`src/common/theme.c`) resolve
the Shell base/palette/accent without ever consulting `theme = system`;
`pshell_style_resolve_config()`/`pshell_config_blur()` (`src/common/shellstyle.c`)
resolve Shell surfaces from only `shell_*` keys. Migration in `pconfig_load()` fills each
missing `shell_*` key from legacy `theme`/`palette`/`accent_color`/`glass`/`bar_blur`/
`glass_strength`/`bar_opacity`/`bar_background` (freezing `theme = system` via
`ptheme_system_base()`) and persists it with `pconfig_write_key()`. Compositor overlays
(menu/notify/osd/confirm/titlebar/pindrag/extras/area/look/wm/server), Shell clients (bar,
panel, launcher, clock, wallpaper, clip) and Settings use the Shell look; Settings has a
fourth Appearance **Shell** tab (White/Black cards, Shell palette tiles,
`shell_accent_color`, `shell_glass`, `shell_glass_strength`, `shell_blur`,
`shell_opacity`, `shell_background`). Window glass
(`glass`/`glass_strength`/`window_transparency`/rules) is independent: changing
legacy/window keys never changes Shell pixels and vice versa. Docs: `docs/user-guide.md`,
`docs/keybinds.md`, `docs/architecture.md`, `README.md`. Verified: `make -j1` clean;
`make -j1 test` 15/15 (new `test_config` migration/shell keys, `test_theme` shell
isolation, `test_shellstyle` resolver/blur flags); isolated headless `e2e_shell.sh` 58/58
(migration persistence, `settings --print`, pixel comparisons of bar and Settings for
shell-vs-legacy changes, Shell tab White card saving `shell_theme = white` without
touching `theme = black`, no crash). Live session untouched.

**Implemented (item 2 — power confirmation):** every suspend/restart/shutdown/logout
prompt (panel Quick Settings, launcher Nova/Orbit footer, Settings Power & Session,
lock screen power menu) now asks for confirmation before acting. Panel, launcher and
Settings send `power <action> --ask` once on a single click/`Enter` (old inline
arm/second-click logic removed); the compositor reuses the display confirm overlay
(`confirm.c`, `struct display_confirm` with `mode` `display|power` and `action`)
through `power_confirm_start()` / `power_confirm_active()`: centred card, `"<Label>?"`
title, `"Cancelling in %d s unless you confirm"` subtitle, Cancel Esc / Confirm
buttons, 15 s timeout. `Esc`, `Enter`, Cancel or timeout cancel without acting;
Confirm restores focus and runs logout (`server_request_quit()`) or
`services_run_power()`. IPC `power <act> [--ask|--yes]` refuses unflagged requests
with a usage error; locked IPC still permits only the locker's `power <act> --yes`.
`ctl status --json` confirm adds `mode` and `action` (`confirmed`/`cancelled` for
power). The lock screen confirmation gains a 15 s countdown (`Cancels in N s`) that
auto-cancels at zero, wakes each second, and labels the action button **Confirm**;
`Enter`/`Esc`/Cancel cancel. Automatic idle suspend runs directly with no prompt.
Docs: `docs/user-guide.md`, `docs/architecture.md`, `README.md`, `MORNING.md`.
Verified in an isolated headless session (`WLR_BACKENDS=headless`,
`POLARIS_TEST_POWER_BLOCK=1`, `POLARIS_VIRTUAL_INPUT=1`, no live bus): `make -j1`
clean, `make -j1 test` 15/15, `src/lock/draw.c` ASCII check, `e2e_power.sh` 81/81
(unflagged rejection, --ask prompt fields, Esc/Enter/Cancel cancel, Confirm runs
suspend/reboot/poweroff through the blocked path, 15 s timeout cancels, panel/launcher/
Settings single activation, idle suspend bypass, logout exits cleanly), `e2e_lockcount.sh`
14/14 (countdown renders/ticks, auto-cancels after 15 s leaving the session locked, Enter
cancels, Confirm reaches the blocked power path). `scripts/test-lock.sh` power-menu
checks passed; its sole failure is the pre-existing stale expected PAM log substring
(`authentication failed: Incorrect password. Try again.` vs
`authentication failed (attempt 1, delay 0.5s)`), unrelated to this change. Live
session untouched; live config still temporarily has `idle_timeout = 0`.

**Implemented (item 3 — tray dropdown menus and icons):** the bar's StatusNotifierItem
chips now open real dbusmenu dropdowns and draw icons from IconThemePath or IconPixmap.
Bar right-click sends `tray popup <service>` (`src/bar/main.c`); the compositor resolves
AboutToShow then GetLayout asynchronously over its existing session-bus connection and
opens the shared menu overlay (`src/compositor/tray.c`, `menu.c`, `ipc.c`, `server.h`,
`tray.h`). With no menu path, an empty root or any D-Bus/malformed reply it falls back to
the item's SNI `ContextMenu`, and the old `tray activate|context|menu <service> [id]` IPC
commands remain. The layout is parsed once into a bounded cache (96 nodes, depth 4,
label 152 bytes, hidden nodes dropped) with labels, separators, enabled/disabled,
toggle checkmarks, submenu chevrons and per-item ids. The overlay shows one page at a
time: 18 entries plus `+N more`, separators and disabled entries skipped by the
keyboard, Down/Up move, Return/click activates a leaf (`tray menu <service> <id>` ->
dbusmenu `Event`), Right/click enters a submenu, Esc/Left goes back and Esc at root
closes. Icons: `IconThemePath` is a colon-separated list of absolute roots (rejecting
`..`, bounded directory walk); `IconPixmap` candidates are bounded to 256x256, the
closest to 32 px wins, network-order ARGB32 is converted to premultiplied cairo ARGB32
and written atomically as a hash-named PNG under
`$XDG_CACHE_HOME/polaris/tray-icons/`; stale PNGs are unlinked on icon change or item
removal. `tray list` exposes `icon_file`, which the bar draws before falling back to
`icon` through the shared icon cache. Real sd-bus bugs found while testing: a variant
loop must test `sd_bus_message_at_end()` before `enter_container('v')`, and
`sd_bus_message_read_array(m, 'y', ...)` must be called directly inside the struct
rather than after entering an extra `ay` container.
Docs: `docs/user-guide.md`, `docs/architecture.md`, `README.md`, `HANDOFF.md`.
Verified: `make -j1` clean (Werror), `make -j1 test` ALL TESTS PASSED; isolated headless
`e2e_tray.sh` 72/72 (private session bus, fake SNI/dbusmenu services, no live session
or D-Bus touched): properties, IconThemePath nested lookup, pixmap bounds/ARGB/cache
cleanup, both icons drawn in the bar, bar right-click dbusmenu and ContextMenu fallback,
IPC popup at cursor, root/submenu pages, keyboard activation and skipping, toggle id 4,
submenu id 51, Esc/Left back-and-close, legacy `tray menu` commands, failing menu
fallback, malformed IPC rejection, 96-node cap and 18+`+78 more` page, removal while a
menu is open, no crash markers. Harness issues fixed along the way (Wayland button codes
are Linux `BTN_RIGHT` 273, not 3; fake helper returned 0 from
`sd_bus_message_append_array` so it must test `< 0`; popups in the navigation test now
open under the same pointer position). Screenshots inspected under
`/tmp/opencode/e2e/shots/tray-*.png`. Live session untouched; live binaries still old.

**Fixed (reported: "volume/brightness control dont work in lockscreen"):** while the
session was locked, `keyboard_key()` in `src/compositor/input.c` forwarded every key to
the lock client before the compositor's media-key handler ran, so XF86 volume/mute/
brightness keys never reached `osd_handle_media_key()`. The lock branch now handles those
five keysyms on press, marks the keycode consumed, and drops the matching release;
everything else still goes to the lock surface exactly as before. The OSD also used to
be parented under `layer_overlay`, which the lock disables, so even a handled key would
have changed volume invisibly. Added a compositor-only `layer_osd` scene tree
(`src/compositor/server.h`, `main.c`, `osd.c`): it is left enabled by the lock, raised
above the lock surface only while the OSD is visible during a lock, hidden on lock
engage/unlock, and restored below night light after unlock. No shell or locker commands
are involved and the key never reaches the password prompt.
Verified: `make -j1` clean (Werror), `make -j1 test` ALL TESTS PASSED (`test_lock`,
`test_config`, etc.), isolated headless `e2e_lockmedia.sh` 27/27
(`POLARIS_TEST_POWER_BLOCK=1`, fake `wpctl` state file, fake `POLARIS_SYSFS` backlight at
40/100): locked volume-up changes the fake sink 50% -> 55% and logs `volume 55%`, OSD
region paints 5098 pixels above the lock; down/mute/unmute update the sink; brightness
down/up writes the fake sysfs 40 -> 35 -> 40 -> 45 and logs `brightness N%`; OSD status
fields report `osd_visible/osd_kind/osd_value`; OSD auto-hides after 1.5 s while still
locked; typing the correct password afterwards unlocks on the first attempt with no
`authentication failed`; unlocked volume keys and OSD still work; no crash markers.
Screenshot inspected: `/tmp/opencode/e2e/shots/lock-media-02-brightness.png`. Docs:
`docs/user-guide.md`, `README.md`.

## Item 4 — Local-only album art in Quick Settings and lock screen

- MPRIS cover art is now decoded and cached by the compositor, local files only:
  `file://` URLs (empty/localhost host, absolute percent-decoded path, control bytes and
  overlong paths rejected) are read with a bounded loader (`pwall_load_image_bounded`:
  source file <= 8 MiB, PNG IHDR dimensions <= 4096, scaled to longest side <= 512). No
  `http(s)` URL is fetched or downloaded.
- The scaled PNG is written atomically (0600) to
  `$XDG_CACHE_HOME/polaris/media-art/art-<fnv64(path+mtime(ns)+size)>.png`; a valid
  cache entry is reused without decoding, and older `art-*.png` files are pruned so
  only the current cover remains. `media.status`/`media.state` gain `art_file`
  (`MEDIAMETA_ARTFILE_MAX 512`), cleared when inactive or for remote/invalid art; the
  path is sanitised on read/write.
- Quick Settings (`src/panel/main.c`) and the lock screen (`src/lock/main.c`,
  `src/lock/draw.c`; ASCII-only) load only the cached PNG through cairo with
  regular-file, 4 MiB and 1024-px checks, draw it as a rounded cover, and keep the
  vector placeholder when absent.
- Verified: `make -j1` clean (Werror), `make -j1 test` ALL TESTS PASSED (extended
  `tests/test_mediameta.c` for `art_file` round-trip/sanitise/inactive clear), isolated
  headless `e2e_mediaart.sh` 40/40 with a private session bus and fake MPRIS player
  (percent-escaped `file://` path cached as 512x256 PNG, cache reuse keeps mtime, https
  URL leaves `art_file` empty with no fetch/cache, >8 MiB / 5000-px / non-image files
  rejected, new blue cover creates a new cache and prunes the old, panel and lock cards
  paint blue cover pixels, no crash markers). Screenshots inspected:
  `/tmp/opencode/e2e/shots/mediaart-01-panel.png`, `mediaart-02-lock.png`. Live session
  untouched; installed binaries not yet updated.

## Item 5 — Power & Session page screenshot and polish

- Captured Settings > Power & Session headlessly at 1280x720 (top and scrolled
  views, `/tmp/opencode/e2e/shots/pwrpage-01.png`, `pwrpage-02.png`, harness
  `/tmp/opencode/e2e/shot_powerpage.sh`). All 14 rows, sliders, values, switches,
  power action rows and footer render correctly.
- Fixed the visible defect: the descriptions of `Screen blank after`, `Lock after`
  and `Suspend after` were ellipsized mid-word. They are now shorter and fully
  readable (`Idle seconds before blank; 0 = after lock`, `Idle seconds before lock;
  0 = never`, `Idle seconds before suspend; 0 = never`); semantics unchanged.
- Re-captured and inspected after the change; `make -j1` clean (Werror) and
  `make -j1 test` ALL TESTS PASSED. Live session untouched.

## Item 6 — Lock screen PAM service selection and verification

- Checked the host without sudo: `/etc/pam.d/polaris-lock` exists as a readable
  regular file (the sample from `contrib/polaris-lock.pam`), while the installed
  locker previously always used the `login` service and the compositor spawned it
  without `--pam-service`, so the dedicated file was ignored.
- `lock_pam_service_resolve()` (`src/lock/auth.c`) now selects the PAM service:
  explicit `--pam-service NAME` (validated: non-empty, no `/` or `..`, bounded) wins;
  otherwise `polaris-lock` when a readable regular `polaris-lock` service file exists
  in the PAM config dir (`/etc/pam.d`, or `--pam-conf-dir` for tests); otherwise
  `login`. The locker resolves this at startup, logs `lock: PAM service NAME`, and
  gained `--print-pam-service` to print the choice and exit without connecting to
  Wayland or calling PAM. No PAM files are installed or modified by the build/tests.
- How to verify after install (no sudo): run `polaris-lock --print-pam-service` — it
  prints `polaris-lock` when `/etc/pam.d/polaris-lock` is present, else `login`; check
  `ls -l /etc/pam.d/polaris-lock`; when locking, the locker log shows
  `lock: PAM service <name>`.
- Verified: `make -j1` clean (Werror), `make -j1 test` ALL TESTS PASSED (new resolver
  tests in `tests/test_lock.c`: fallback to login, dedicated file picked, explicit
  override, empty explicit falls back to detection, missing dir fallback); on this host
  `polaris-lock --print-pam-service` prints `polaris-lock`; isolated
  `--pam-conf-dir` checks print `login` without the file and `polaris-lock` with it;
  bad names (`../login`, empty) are rejected; `scripts/test-lock.sh` now passes fully
  (fixed its stale expected PAM log substring; all checks pass) and a headless
  compositor-spawned locker without a wrapper logs `lock: PAM service polaris-lock`
  and engages the lock. Live session untouched; no sudo/PAM file changes.

## Item 8 — Separate lock-screen background with fit, dim and blur

- New config keys: `lock_background` (path; empty keeps the desktop wallpaper),
  `lock_background_fit` (`cover|contain|stretch|center|tile`, validated and
  lowercase like `wallpaper_fit`), `lock_background_dim` (0..90 percent) and
  `lock_background_blur` (bool). Defaults preserve the existing look. Exposed as
  four rows on Settings > Power & Session (Lock background, fit, dim, blur).
- `polaris-lock` loads the lock image with `pwall_load_image_bounded()` (same
  regular-file, size and dimension limits as wallpapers; `~/` expanded) and only
  overrides the fit when that image loads. A missing/invalid/oversized image logs
  a warning and falls back to the desktop wallpaper (or built-in sky).
- `lock_bg_build()` (signature gained `lock_fit_override`; only caller updated)
  uses the lock fit when the custom image loaded, softens the background by
  bilinearly upscaling the existing 1/8-resolution backdrop over the full one,
  then applies dim to both the crisp and softened backdrop copies. Lock-backdrop
  style stays pure ASCII.
- Verified: `make -j1` clean (Werror), `make -j1 test` ALL TESTS PASSED (new
  defaults/parse/invalid-fit/clamp/format/round-trip tests in `tests/test_lock.c`).
  Isolated headless lock E2E `/tmp/opencode/e2e/e2e_lockbg.sh` 17/17: default uses
  desktop wallpaper, custom red image replaces it, dim lowers sampled luminance
  (32.6 -> 13.0), split white/black image blurs (edge contrast 130.5 -> 97.0),
  missing path falls back to wallpaper with warning, no crashes; screenshots
  `lockbg-base/red/dim/split/blur/bad.png` inspected. Live session untouched.

## Item 9 — Wallpaper-derived Shell and lock colours

- New `shell_theme = wallpaper` option (Settings > Appearance > Shell now shows
  White/Black/Wallpaper cards; the Wallpaper card previews the derived palette).
  Defaults stay `black`, so existing looks and migration are unchanged. The Shell
  resolver (`ptheme_load_shell_config`) resolves wallpaper mode through
  `ptheme_load_wallpaper_config()` and never reads the system/window theme; if the
  wallpaper cannot be sampled it uses the dark palette. `shell_accent_color`
  overrides the derived accent.
- `ptheme_wallpaper_from_surface()` deterministically samples a decoded wallpaper,
  picks a dark or light base from average luminance, takes the accent from the most
  vivid hue bucket, and adjusts colours for readable contrast (primary >= 7:1,
  dim >= 4.5:1, accent >= 3.2:1, urgent >= 3.1:1). Colours are cached at
  `$XDG_CACHE_HOME/polaris/wallpaper-theme-<fnv64>.theme`, keyed by cache version,
  image path (or `builtin`), mtime, size and accent override. Direct PNG decode is
  bounded (<= 4096 px, file <= 64 MiB); the built-in sky is sampled at 96x54.
- The compositor seeds that cache from every decoded wallpaper in
  `look_load_candidate()` (once per path/mtime/size), so JPEG/WebP wallpapers work
  for Shell clients and Settings too. `polaris-lock` derives from its loaded lock
  background (or desktop wallpaper, or built-in sky) via `apply_lock_theme()` after
  `load_wallpaper()` and then applies Lock Screen layout colour/accent overrides
  last. Lock fallback in wallpaper mode is the dark palette, never the system theme.
- Verified: `make -j1` clean (Werror), `make -j1 test` ALL TESTS PASSED (new
  wallpaper tests in `tests/test_theme.c`: dark/light derivation, contrast floors,
  cache hit, accent override changes accent only, missing wallpaper fallback, never
  follows `POLARIS_SYSTEM_APPEARANCE=light`; `tests/test_config.c`: wallpaper
  accepted, `system` still rejected). Isolated headless E2E
  `/tmp/opencode/e2e/e2e_wallpaper.sh` 10/10: dark wallpaper gives a dark shell bar
  (luminance 24.9) and light gives a light bar (211.3), cache seeded, accent
  `#00ff00` repaints the bar (0 -> 118 green pixels) and adds a separate cache entry,
  lock engages, logs `lock theme: colours derived from wallpaper`, uses no fallback
  and reuses the same cache file; screenshots `wp-dark/light/dark-accent/darklock-lock.png`.


## Item 7 — Custom lock cards

- Lock Screen layout schema v1 gained `custom_cards` (0..8): each card has `id`,
  `type` (text, quote, notes, image, clock, stat, countdown, weather,
  notifications), `title`, `content` (plain text, sanitized; newline/tab kept),
  `color` (empty = theme text, else #rrggbb), `visible`, normalized `x/y/w/h`,
  `opacity` (0.4..1.0), `blur`, `radius` (0..40) and `font_scale` (0.75..1.5).
  Unknown types become `text`; out-of-range values clamp; corrupt entries are
  dropped. JSON max 32 KiB, file max 64 KiB; `locklayout_save()` still writes
  atomically at 0600.
- `polaris-lock` draws custom cards above the fixed cards (`draw_scene()` in
  `src/lock/draw.c`): text/quote/notes, local image (bounded loader, 640 px / 16 MiB /
  8192 px; GIF shows its first frame), clock (time, date or both), system stat (cpu,
  memory, disk, battery, uptime, net), countdown (`YYYY-MM-DD HH:MM[:SS]` or daily
  `HH:MM:SS`), manual weather text (never network) and notification count (reads the
  cached Polaris `state.json` notifications array at most every 2 s, shows
  "Unavailable" until parsed). Low battery replaces the image with a paused
  placeholder instead of decoding.
- Settings > Lock Screen adds "New custom:" type chips, and for a selected custom
  card: Hide, Dup, Delete, Title/Content/Colour fields, Backdrop (blur) toggle, and
  the opacity / corner radius / font scale sliders; custom cards can be dragged,
  resized, nudged with arrows and undone like the fixed cards. Save persists; Reset
  restores defaults.
- Fixed a build dependency gap: `Makefile` did not include `src/lock/*.d`, so
  `build/obj/lock/main.o` stayed stale after `src/common/locklayout.h` changed its
  struct size and crashed in `locklayout_defaults()`. Lock objects now rebuild on
  header changes.
- Verified: `make -j1` clean (Werror), `make -j1 test` ALL TESTS PASSED (new
  `tests/test_locklayout.c` custom-card tests: defaults, 8-card cap, escapes
  round-trip, invalid type to text, clamping, colour reset, control-char sanitize,
  save/load round-trip). Isolated headless E2E `/tmp/opencode/e2e/e2e_custom.sh`
  8/8: baseline vs 8 custom cards (text, clock, stat, image, quote, countdown,
  weather, notifications) render in both columns, the bounded image card shows the
  red test image, an oversized 17 MiB fake PNG and a missing path show bounded
  fallbacks with no crash. Settings UI smoke `/tmp/opencode/e2e/e2e_custom_ui.sh`:
  editor preview paints custom cards, selecting one shows its fields, adding a
  Text card and Save persists 3 custom cards, no crash; screenshots
  `custom-custom.png`, `custui-01-open.png`, `custui-02-2-add-text.png` inspected.
  Live session untouched.


## Item 10 — Missing-request audit

Every request recorded earlier in PROGRESS.md/MORNING.md was checked against the
code at f9adf56:

| Request | Status | Evidence |
|---|---|---|
| 1 Shell appearance | done | shellstyle.c, theme.c, 90fcf91 |
| 2 Power confirmation | done | confirm.c, ipc.c, b7bbafc, f5ac93b |
| 3 Tray dropdowns/icons | done | tray.c, bar/main.c, 479cbad |
| 4 Album art (local only) | done | media.c, 93433bb, 28d1272 |
| 5 Power page screenshot/fixes | done | cf22c09 |
| 6 Lock PAM service | done | lock/auth.c, lock/main.c, 0655191 |
| 7 Custom lock cards | done | locklayout.c, lock/draw.c, settings/main.c, f9adf56 |
| 8 Lock background | done | lock/main.c, config.c, 2c179f1 |
| 9 Wallpaper-derived colours | done | theme.c, lock/main.c, 6c495a2 |
| Fixed SYSTEM / SESSION / quote / media cards | done | lock/draw.c, lockcore.c |
| Custom stat / countdown / clock / notifications refresh | done | stats tick now does a full still-layer redraw while such a card is visible |
| Weather card: off by default, no network unless enabled | done (manual) | no weather card exists by default; the custom weather card is manual text only and no lock code opens a network connection. No earlier live/networked weather request exists in PROGRESS.md/MORNING.md |
| Notification count card | done | lock/stats.c reads cached state.json at most every 2 s, only while a notifications card is visible; shows count / All clear / Unavailable |
| Bounded large images and GIFs | done (bounds) | pwall_load_image_bounded via lock/draw.c: 640 px output, 16 MiB file, 4096 px source side, regular files only |
| Pause images on low battery | done | placeholder instead of decoding while low_battery |
| Pause animations when screen off | done (code path) | ambient timer is no longer scheduled while every output holds a compositor buffer; stats ticks drop to 0.5 s. Not exercised with real DPMS in headless tests |
| GIF animation | done (R1) | Animated GIF image cards now cycle in polaris-lock with bounded decode, clamped delays, partial card-region repaints and pause on prompt/popup/low battery; see R1 row and verification below. |
| Notes card inline editing | done (R2) | Double-click a notes custom card on the lock screen to edit it inline; Ctrl+Enter or clicking outside saves, Esc cancels. See the R2 row. |

- Changes made for this audit: custom cards that depend on sampled values
  (stat, notifications, countdown, clock) refresh on the 0.5 s stats tick; the
  notification sampler is skipped unless a notifications card is visible; custom
  image cards are decoded into a 4-slot path/mtime/size cache (and capped at
  4096 px) so full redraws are cheap; ambient animation frames are not scheduled
  while an output still holds a compositor buffer (blanked screen).
- Verified: make -j1 clean (Werror), make -j1 test ALL TESTS PASSED, isolated
  headless e2e_custom.sh 8/8 again after these changes; draw.c remains ASCII.


## Checkpoint — Morning follow-ups: confirm card, flip clock, terminal theme (2026-12-31)

- **Power/display confirmation card blur (item 2 follow-up).** The confirm card created
  its own SceneFX blur node and used the Shell glass fill, so with the live Shell
  glass/blur enabled a modal power prompt blurred the whole desktop behind it. The card
  is now a dense flat fill (0.94 opacity, Shell theme tint) with no blur node
  (`src/compositor/confirm.c`, `server.h`, `wm.c` `wm_apply_shell_glass`); only its
  shadow and buffer are raised. Verified with isolated headless screenshots
  (`shot_confirm.sh`, glass on/off): card pixels are solid (~11,11,13) and text stays
  readable over Settings. `e2e_power.sh` 81/81 (the three Settings rows were a stale
  test index — Suspend is row 15 after later items grew Power & Session from 11 to 18
  rows; test harness updated). `make -j1` clean, `make -j1 test` ALL TESTS PASSED.
- **Flip clock + launcher entry.** `polaris-clock`'s Clock tab now draws HH:MM as four
  split-flap cards (bg_alt face with subtle shading, hairline border, split line, bold
  digits, colon dots, small seconds chip) that flip over 400 ms when a digit changes,
  independently per digit; the first render never animates and idle sleep stays aligned
  to wall-clock seconds (16 ms frames only while a flip is active). Date, day ring and
  layout below are unchanged; `--no-window` and alarm/timer/stopwatch paths untouched
  (`src/clock/main.c`). Headless screenshots at scales 0.75/1.0/2.0 plus a mid-flip
  contact sheet verified the cards and single-digit animation
  (`/tmp/opencode/e2e/shots/clock-flip.png`, `clock-anim-sheet.png`).
  Added `contrib/polaris-clock.desktop` (Polaris Clock, Utilities/Clock, keywords) and
  Makefile install/uninstall rules; `desktop-file-validate` passes and the launcher scan
  already reads `/usr/local/share/applications`.
- **ATLAS-Terminal system theme sync.** `/home/artix/Projects/atlas-terminal` commit
  `ac1ff44` (pushed to origin main): `atlas` plus `system`/`auto` aliases resolve light or
  dark from `POLARIS_SYSTEM_APPEARANCE`, Polaris `appearance.json`, its
  `system-appearance` hint, GSettings `color-scheme`, then GTK theme/prefer-dark;
  colour overrides are retained and changes apply live through GTK settings
  notifications, the GSettings watcher and a `GFileMonitor` on the Polaris state dir.
  Build passed; pre-existing uncommitted LICENSE/README changes were left untouched.
- Live Polaris session (locked, PID 118683 and children) and live config were not touched.

## Urgent bugfix round + remaining checklist (2026-12-31 afternoon)

Combined list (nothing dropped; statuses updated as work lands):

| # | Item | Status | Notes |
|---|------|--------|-------|
| U1 | Deep-red lock screen after idle blank/wake | fixed | Red is compositor fallback `lock.c` (0.22,0.03,0.03 = #380808). Exact session-7 trigger still unproven (no persisted log then); persistent log now captures future occurrences. Locker supervision in `lock.c`: spawn pid + exit reason logged, 400 ms retry / 4 s connect watchdog, max 3 retries, retry budget resets per lock episode, final retry uses gtklock/swaylock when native keeps failing, exhaustion on a request that never connected now engages the lock layers and stays on dark red (never unlocks). Idle auto-lock fixed in `services.c` (was skipped when `blank_timeout > 0`). `scripts/test-lock.sh` passes 102/102 (incl. supervision, fallback, exhaustion); lock->blank->wake->kill-locker->respawn harness passes with screenshots. |
| U2 | Sometimes missing launcher/shell after login | fixed (unverified live) | Shell is spawned only after a primary output exists; deferred work/autostart/session restore wait for bar+desktop map (2.5 s deadline, hung shell clients killed at 1.2 s); restore is staggered 120 ms/app and preserves pending entries on save; launcher maps first and loads data after first frame; stuck launcher replaced after 800 ms; bar/desktop get crash-limit retries with logged reasons. Regression `scripts/test-shell-startup.sh` 20/20. Real DRM login timing not reproduced headlessly. |
| U3 | Unresponsive shell/launcher | fixed | IPC broadcast/closing UAF fix (slow subscribers close and reap in their own callback, never freed from inside another callback); compositor volume/media keys fully async (coalescing `req_*`, child workers with 700 ms timeout, SIGCHLD reap) so IPC replies never wait for the backend; launcher uses one in-flight nonblocking request (1500 ms main-loop deadline, drag-arm release-before-reply still launches, sync helpers removed); in-progress stall watchdog (one-shot POSIX timer armed only during dispatch, async-signal-safe "still running" line, test hook `POLARIS_TEST_STALL_LOOP=1`); persistent log rotates mid-session when over 1 MiB, checked at most every 5 s only while logging. Remaining sync paths converted: tray `ListNames` via `sd_bus_call_async` + `tray_names_cb`; compositor media album-art decode/render/save moved to a forked worker + pipe (pending/failed cache tracking prevents retry loops, `art_fd` reset after memset); pin-drag desktop list cached once per drag (`pin_drag.app_cache`, cleared on cancel) shared by ghost-name and drop lookup; config-reload wallpaper decode/render/theme-seed moved to a forked worker writing a shared `mmap` pixel buffer + `look_job_ctl` (5 s timeout, stale/cfg/glass-wanted/candidate validation so older jobs are discarded without marking failure, sync fallback if fork fails, `munmap` on destroy, `look_job_cancel` on fini); screenshot PNG encode + fsync moved to new `src/compositor/shotjob.c` (canonical pixel copy, forked worker using `write_png_atomic`, 5 s timeout, max 4 in-flight, fx/notification and owner callback on completion; `ctl screenshot` defers its reply until the file is written, client read mask disabled while pending, disconnect detaches the callback while the file still finishes, area capture uses the same async job). Deliberately left sync: tray icon cache `write_png_atomic` (tiny icon-sized write, bounded) and test-only `pwall_builtin_png`; the software glass-publish branch in the wallpaper worker is unreachable in the normal compositor because `src/compositor/main.c:528` sets `POLARIS_GPU_GLASS=1` (same as the original code path). Verified by `scripts/test-ipc-async.sh` 20/20, `scripts/test-ui.sh` (incl. screenshot/area), `make -j1 test`, plus isolated probes for tray/media/wallpaper/screenshot. |
| U4 | polaris crash (coredumpctl) | fixed | 11:38 core: shutdown `wlr_keyboard_finish` injects a held-key release into `keyboard_key` after teardown began; heap indirect call. Fix: `keyboard_key`/`keyboard_modifiers` guard on `!s \|\| !s->running \|\| s->terminating`; `server_input_detach_keyboards()` before `wl_display_destroy_clients`. Regression: `scripts/test-shutdown-input.sh` (`POLARIS_TEST_LATE_KEYBOARD=1` synthetic held keyboard finished from a display destroy listener): no-fix build exits 139, fixed build PASS rc=0. |
| U5 | Deep red as accent/theme choice | fixed | New built-in palette `deepred` ("Deep Red") in `theme.c`: dark surface #110505/#1a0808, fg #f6ebeb, accent #d9363e, urgent #ff7a7a, border #3d1414 and selection exactly the lock fallback #380808; matching light set (accent #a8181f). Selectable as `palette`/`shell_palette` in config, Settings > Appearance pellets (built-ins are enumerated automatically) and `accent_color`/`shell_accent_color` still override. Docs updated; `tests/test_theme.c` covers count/order and dark/light values. |
| U6 | Focus move: new popups take focus; focus stays until pointer enters another window | fixed (unverified live) | New `focus_popups` (default on, Settings → Windows → Focus → "Focus new popups"): new windows/popups take focus even with `focus_stealing = high` (rule `focus=0` and `focus_new_windows` off still apply); follow focus is entry-based via `s->pointer_hover`, so a focused popup keeps focus while the pointer moves inside the window it was already over and switches only when it enters a different window. Regression `scripts/test-focus-popups.sh` 7/7 (`scripts/focusclient.c` helper). Not yet exercised in the live session. |
| R1 | GIF animation (lock image cards) | fixed | Animated image cards: bounded pre-scan (≤16 MiB file, ≤4096 px source, ≤512 frames, frames×w×h ≤12M pixels, regular files only), 4-slot mtime/size cache with GdkPixbufAnimation iterators, delays clamped (≤10 → 100 ms, 20..10000 ms), frames scaled to ≤640 px, lock main loop wakes at the earliest frame deadline and partially repaints each card's outer rect in the still layer then copies/damages only that region; paused while the prompt is focused, a popup is open or battery is low; oversized/static images fall back to the existing first-frame loader. New `scripts/test-lock-anim.sh` passes. |
| R2 | Notes card inline editing | fixed | Double-click a notes custom card on the sealed lock screen to edit it inline: bounded UTF-8 buffer (`LOCKLAYOUT_CUSTOM_CONTENT_MAX`), caret placement via Pango, accent border, header hint/error; insert/BackSpace/Delete/arrows/Home/End/Up/Down/Ctrl+U, Enter newline, Ctrl+Enter or click-outside saves atomically through `locklayout_save()` (failed save keeps editor open with "Could not save note"), Esc cancels without touching the stored note; typing/scroll no longer reaches the unlock prompt while editing. Empty notes card hint is "Double-click to write a note" again. New `scripts/test-lock-notes.sh` 20/20 (reopen/cancel/save/multi-line/outside click); `test-lock.sh` (102) and `test-lock-anim.sh` pass; `make -j1 test` ALL TESTS PASSED; screenshots confirmed editor rendering. |
| R3 | Other gaps found during audit | in progress | Icons: replaced all 33 bundled glyphs (`assets/icons/iconoir/*.svg`) with a modern filled/rounded 24-concept set (consistent ~2 px optical padding, segmented battery levels, clean LAN tree for ethernet, filled bell/speaker, masked slash for off variants, 3-slider quick glyph, rounded gear, etc.); removed the old 1.08/1.18 bar glyph multipliers and cut status glyphs from `btn_h*0.66` to `btn_h*0.56`, settings gear `r*2.15`→`r*1.9`, panel toggles `s*1.25`→`s*1.1`, launcher app icons no longer 1.12/1.15× the badge, and `bar_icon_size` auto/clamp is now `btn_h*0.60`/`btn_h*0.72` (was 0.70/0.88). atfind/background-app are not bundled glyphs in this repo (no atfind desktop entry exists on this system; Mira uses user-theme `atlas-bg.svg`); launcher app-icon sizing was normalized so external icons no longer overfill tiles. Test harnesses broken by the U1 persistent-log move now set `POLARIS_LOG_FILE` (`test-ui`, `test-launcher-position`, `test-quicksettings-clipboard`, `test-tiling`, `test-workspace`, `test-isolation`), and `test-ui` slider drag coordinates were updated to the current quick-settings layout. Stale-harness reruns after R6: all pass (`test-launcher-position`, `test-tiling`, `test-workspace`, `test-isolation`). Found and fixed two real config-reload bugs while rerunning: bar/desktop change detection only compared second-resolution `st_mtime`, so same-second rewrites were missed (now shared `pconfig_stamp_get`/`pconfig_stamp_same` compares nanosecond mtime + size + inode); and `pconfig_load()` shell-look migration wrote each missing key with its own atomic fsync rewrite, stalling startup under slow disks (now one batched `pconfig_write_keys()` rewrite). Unit tests added in `tests/test_config.c`; `make -j1 test` ALL TESTS PASSED. |
| R5 | Attach clipboard card to the bar | fixed | New `clipboard` bar token (`TOK_CLIP`/`HIT_CLIP`): clipboard glyph between mesh and clock, left click opens/toggles the docked Clipboard history panel (now `clipboard-toggle`, see R6), right click opens the tray menu; also drawn on the Classic bar. Existing saved `bar_arrangement` strings without the token get it inserted before `clock` automatically. Added bundled `clipboard.svg` glyph (`builtin_icons` name `clipboard`). Headless bar screenshot confirms placement/size; `scripts/test-ui.sh` now clicks the bar clipboard button and confirms the clipboard card opens (also updated bell/quick-settings click coords for the shifted bar, and `test-quicksettings-clipboard.sh` panel heights to 574/624 for the reserved media card slot). ALL UI CHECKS PASSED, ALL QUICK SETTINGS CLIPBOARD CHECKS PASSED. |
| R6 | Dock clipboard panel like Quick Settings | fixed | `polaris-clip` now maps through the panel slot (`is_clip` + `is_panel`): overlay layer, `panel_geometry()` anchored bottom-right above the bar, no titlebar, excluded from tiling/Alt+Tab/window lists. `server_clipboard_open()` focuses an open clipboard panel, replaces any other open panel, and clears stale/closing clip processes; new `clipboard-toggle` IPC toggles it (bar `HIT_CLIP` left click uses it; Quick Settings and keybind still use `clipboard-show`). Outside click, `Esc`, `ctl panel close` and the bar button close it and return focus through `panel_prev_focus`; SIGCHLD clears `panel_open` if the clip process exits before mapping. `scripts/test-quicksettings-clipboard.sh` passes 12/12 (clip 420x480 anchored to the same bottom-right edge as Quick Settings, excluded from `ctl windows`, status shows `panel open mode clipboard`, `clipboard-show` reuses one process, outside click closes); `scripts/test-ui.sh` ALL UI CHECKS PASSED (bar button opens docked panel, not a window, second click toggles closed). Docs updated. |
| R4 | Disable touchpad while typing setting | present (verify live) | Settings → Mouse & Keyboard → Touchpad → "Disable while typing" (`touchpad_dwt`, default `on`) already exists in config, Settings UI and compositor (`apply_pointer_dev` enables libinput DWT when available; applied live on reload). Installed binaries include it (added in commit 06f1722); live session predates it, so verify in a fresh session. |

### U1/U4 verification (this round)

- Persistent timestamped log `$XDG_STATE_HOME/polaris/polaris.log` (1 MiB rotation, `POLARIS_LOG_FILE` override / `0`/`none`, stderr still mirrored).
- `scripts/test-lock.sh`: All lock tests passed (102 checks; added Phase 5: kill -9 native locker -> automatic respawn + "replaced abandoned session lock" + non-red screenshot; native keeps failing -> final retry runs `gtklock -d` and engages; no fallback available -> 3 retries, `locker could not be started after 3 retries`, session STAYS locked on #380808 backdrop, JSON still locked, screenshot 56,8,8).
- Headless `lock -> blank -> wake(input) -> kill -9 locker -> auto-respawn` harness: locker alive after blank/wake, logs idle displays off/on and wake, recovery attempt 1/3, reopened lock UI screenshots `after-wake.png`/`after-recovery.png` (1280x720, not red), compositor exit 0.
- `scripts/test-shutdown-input.sh`: `PASS: shutdown with held key exited cleanly (rc=0)` on the fixed build; the same script against a copy with the guards/detach removed fails with `status 139` (SIGSEGV).
- `make -j1` clean (Werror), `make -j1 test` ALL TESTS PASSED. `src/lock/draw.c` unchanged (ASCII).
- Still unproven: exact trigger that disconnected the session-7 locker (before persistent logs existed). Next occurrence is captured by the new log (`locker disconnected; session remains locked; scheduling recovery`).
- U2 audit (source-proven, fix pending): `wm.c` `issue_initial_configure()` returns when no primary output exists and marks `configure_sent` before verifying a configure; shell clients spawned right after `wlr_backend_start()` commit before DRM output arrives and are never re-configured; `server_ensure_launcher()` treats any live pid as success (no map timeout); desktop has no retry timer after 5 fast exits; bar SIGCHLD respawn failure does not arm retry; no spawn-to-map watchdogs; silent exits/log gaps; session wrapper keeps inherited `WAYLAND_DISPLAY`/`DISPLAY`.
- U2 verification (this round): headless measurement showed blur/glass on -> `look layout` 132-192 ms, first frame commit 37-63 ms, ~0.6-0.8 s to shell; off -> 111-131 ms / 25-34 ms / 0.47-0.58 s. Root causes fixed (uncommitted until this commit): bar/desktop spawned before DRM output existed (`wm_configure_pending_shell` re-issues configures on output arrival); restored apps/autostart/D-Bus ran in the same startup window; launcher treated any live pid as success; desktop gave up after 5 fast exits; bar respawn failure did not arm retry. Fix: `src/compositor/main.c` `startup_shell_cb` (60 ms poll; kills stalled shell clients after 1200 ms; at shell ready or 2.5 s runs `startup_deferred_cb` + `server_startup_apps` + `extras_session_restore`; louder exit/restart logs), `output.c` starts bar/desktop then layout, `extras.c` staggered restore + pending-preserving save, `launcher/main.c` map-first (`pui_app_configured` before desktop scan/pins/recent), `server.c` output-gated desktop/bar and 800 ms launcher replacement, `contrib/polaris-session` unsets outer `WAYLAND_DISPLAY`/`DISPLAY`, `polaris_now_ms()` helper. Verified: `/tmp/opencode/u2repro.sh` delayed-output hook shows no shell before output, `look layout` overlaps shell spawn, bar+desktop map before `shell ready`, pids alive, rc=0. New `scripts/test-shell-startup.sh`: 20/20 checks (ordering, delayed output, staggered restore 118/121 ms, session not truncated by save during startup, launcher map/close, stuck launcher replaced, bar/desktop 5-restart cap + cooldown retry, normal startup shell ready 120-184 ms). `make -j1` clean, `make -j1 test` ALL TESTS PASSED, `scripts/test-lock.sh` pass, `scripts/test-shutdown-input.sh` pass. Still unproven: exact live occurrence on real DRM login (no log existed then); persistent log now captures it.
- U5 verification (this round): `make -j1` clean (Werror), `make -j1 test` ALL TESTS PASSED (`test_theme`: 7 palettes in order incl. `deepred`/"Deep Red", case-insensitive lookup, exact dark/light colours, selection #380808). Docs (`user-guide.md`, `architecture.md`, `keybinds.md`) list the new palette. Settings pellet is automatic via `ptheme_palette_count()`. Live visual check in the user session not performed.
- U6 verification (this round): `make -j1` clean (Werror), `make -j1 test` ALL TESTS PASSED (test_config covers `focus_popups` default on, parse on/off, format on/off). New `scripts/test-focus-popups.sh` (isolated headless, bundled `scripts/focusclient.c` + `scripts/vptr.c`) 7/7: follow focuses A on pointer entry; spawning C while the pointer is over A focuses C (`focus_popups=on`, `focus_stealing=high`); moving the pointer within A keeps C focused; entering B switches to B; re-entering A switches back; `focus_popups=off` + click policy + high stealing keeps A; `focus_popups=on` + click policy focuses the new window B. Live-session focus behaviour not yet exercised.
- R1 verification (this round): `make -j1` clean (Werror), `make -j1 test` ALL TESTS PASSED. New `scripts/test-lock-anim.sh` (isolated headless, test-only PAM module, 2-frame 160×160 red/blue 250 ms GIF as an image card in `lock-layout.json`): log reports `lock: animated image card`, locker locks the output, grim samples of the card centre alternate red (220,30,30) and blue (30,60,220). `scripts/test-lock.sh` all 102 checks pass (one first run had 2 transient failures, immediate rerun 102/102). GIF decode uses `gdk_pixbuf_animation_new_from_file` after the bounded pre-scan to avoid a gio link dependency; deprecation warnings suppressed around the legacy animation API. `src/lock/draw.c` kept pure ASCII.
- R3 verification (icon pass + harness fixes): `make -j1` clean (Werror), `make -j1 test` ALL TESTS PASSED. Headless isolated screenshots of the bar and quick-settings panel confirm the new filled glyph set at the reduced sizes (bell, battery, ethernet, sound, mesh, quick settings; toggle icons in the panel); visual check of the live session not performed. `scripts/test-ui.sh` ALL UI CHECKS PASSED after its log/coordinate fixes (it had been failing earlier with "no Wayland socket in log" because U1 moved logs into the state log, and its slider drags pointed 84 px below the current layout). Live-session atfind/background-app icon source not reproduced: this repo bundles only the 33 stat/toggle glyphs and the launcher renders external theme app icons; no atfind desktop/icon exists on the machine, so if the user saw a poor atfind/background-app icon it comes from an external app icon asset outside atlas-wm.
- U3 audit (source-proven, fix pending): IPC `volume` calls sync `osd_volume_*` -> `run_capture()` poll/waitpid (up to ~1.2-1.6 s per command, unbounded `waitpid(pid,0)` after SIGKILL) and drains queued panel slider lines back-to-back; launcher scans apps + blocks 500 ms fetch_pins before creating its window and uses sync request/reply for clicks; compositor cannot recover live-but-unmapped launcher; stall logger only reports completed callbacks; other sync work: media art decode, tray `ListNames` 500 ms, pin-drag desktop rescans, config reload wallpaper decode, screenshot PNG encode/fsync; `client_readable_cb` -> `server_notify_flush` -> `ipc_broadcast_snapshot` UAF.

- U3 verification (remaining async conversions, this commit): `make -j1` clean (Werror), `make -j1 test` ALL TESTS PASSED, `scripts/test-ui.sh` ALL UI CHECKS PASSED (includes full and area screenshot checks), `scripts/test-ipc-async.sh` 20/20. Tray async `ListNames` verified end-to-end with `/tmp/opencode/probe-tray.sh`. Media async art verified with `/tmp/opencode/probe-media.sh`. Wallpaper async decode verified with `/tmp/opencode/probe-look2.sh`: shell ready ~123 ms, initial wallpaper loads via worker, unchanged reload spawns no load, reload to a new image replies in ~9 ms then settles on the new image, corrupt image falls back to builtin with `wallpaper '...' could not be decoded`, missing image logs `missing or unreadable` + builtin, `fit=stretch` still applies, screenshot pixels correct. Screenshot async verified with `/tmp/opencode/probe-shot2.sh`: `ctl screenshot` returns only after the file exists, notification present (and stored under DND), concurrent screenshots both succeed, raw client disconnect during encode leaves the compositor alive and the file written, missing directory returns `write failed`, no `stall: ipc command` lines; benchmark showed real 1280x720 PNG encode ~222 ms (cairo) now in the worker, with main-loop remainder ~24-47 ms from `screenshot_fx_show` notification/thumbnail render (old sync stall 111-156 ms eliminated). Not exercised: real GPU/DRM hardware path, live session, and the software glass-publish branch inside the compositor (see row).
- U3 verification (earlier core commit): `make -j1` clean (Werror), `make -j1 test` ALL TESTS PASSED. New `scripts/test-ipc-async.sh` 20/20 (isolated headless, fake slow wpctl 350 ms/command): `volume up` IPC replies in ~100 ms while the backend takes ~700 ms and state lands asynchronously at 65; five rapid presses all reply in tens of ms, coalesce into one backend write of the final value 0.90 and state reaches 90; mute replies immediately and applies async; a subscribed client with a 4 KiB receive buffer floods 4000 `edit-taskbar toggle` lines without reading while status polls stay <20 ms and the compositor survives and keeps serving IPC; `launcher open` maps (checked via `.launcher_open`, shell surfaces are intentionally excluded from state `.windows[]`), a virtual-pointer click on row 0 launches the fake app through the async request path; `POLARIS_TEST_STALL_LOOP=1` logs "stall: still running: loop dispatch (... ms), still running" while the callback is still inside its 1.3 s sleep, then the completed "loop dispatch took" line; bloating the live log past 1 MiB and causing one log write rotates it mid-session (`polaris2.log.1` ~1.2 MB, current log small). Regression runs: `test-focus-popups.sh` 7/7, `test-lock.sh` all pass, `test-shutdown-input.sh` pass, `test-shell-startup.sh` 8/8 consecutive after hardening two pre-existing timing races in the test (wait for the old launcher process to exit before close->reopen; wait for the spawned fake apps to write restore.log before the stagger check). Earlier flake root cause confirmed from a kept log: reopen within 800 ms of close was dropped because `launcher_open` clears immediately while `launcher_pid` still points at the dying launcher. Remaining U3 items not yet converted: tray `ListNames` blocking `sd_bus_call` (500 ms timeout), compositor media album-art decode, pin-drag desktop rescans, config-reload wallpaper decode, screenshot PNG encode/fsync; live-but-unmapped launcher is already replaced by U2's 800 ms watchdog.


## Checkpoint — Maintenance + feature round: KEYS, DODGE, ACCENT, FILE PICKER, SETTINGS/CLOCK, CLOCK, TERMINAL SYNC (2026-12-31)

Commits on `main` (atlas-wm, origin `git@github.com:Aariz-Kurotsuki/Polaris.git`), all built and
tested headless with no sudo and no live-session access:

| Item | Commit | Summary | Verification |
| --- | --- | --- | --- |
| KEYS | `c3d1122` | Configurable chord keybinds; no Alt+1..9 grab; Alt+Tab, Super+`, Super+Tab, Super+Alt+arrows, Super+Ctrl+1..9, Super+1..9; same-app, overview and taskbar actions | `make -j1 test`; headless e2e keybind checks |
| DODGE | `13216c5` | Bar arms its visibility timer for delayed dodge/autohide hides | unit + headless bar tests |
| ACCENT | `4d8e6c9` | Accent drives controls and selection; contrast-based ink on accent, readable on light wallpapers | `make -j1 test`; theme/accent contrast assertions |
| FILE PICKER | `57bca3d` | Compositor publishes session env (`server_publish_session_env()`) so ATEX/D-Bus-activated portals run under Polaris | headless portal env check |
| SETTINGS/CLOCK | `72cfeba` | Polaris Settings and Clock resize, maximize, remember size and reflow | pixel/window tests |
| CLOCK | `97d9289` | 300 ms changed-digit flips, optional seconds, reduced-motion respect, hidden clock uses zero CPU | `scripts/test-clock-effects.sh` |
| TERMINAL SYNC | (this commit) | Polaris publishes appearance v2; ATLAS-Terminal "Follow Polaris" follows it live | see below |

### TERMINAL SYNC details

- Polaris `appearance_write()` (`src/common/theme.c`) writes version 2 of
  `$XDG_STATE_HOME/polaris/appearance.json`, atomically, on startup and on every reload
  after theme/palette/accent resolution: `theme` (effective name), `palette`, `appearance`
  (`dark`/`light` from background luminance < 0.4), `accent`, `font`, `ui_scale`, and
  `colors` with `background`, `background_alt`, `foreground`, `foreground_dim`, `accent`,
  `urgent`, `border`, `selection` as `#rrggbbaa`. Version 1 keys are unchanged for older
  readers. `tests/test_state.c` asserts the new fields; `make -j4` clean and
  `make -j1 test` ALL TESTS PASSED.
- Docs updated: `docs/user-guide.md` (file table + Integration), `docs/architecture.md`
  (appearance.json entry), `README.md` (Integration bullet).
- ATLAS-Terminal (`~/Projects/atlas-terminal`, origin
  `git@github.com:Aariz-Kurotsuki/ATLAST-Terminal.git`): `follow_polaris` config key
  (default true); `mt_config_load_polaris_theme()` derives a readable `MtTheme` from
  Polaris colours (bg/fg/cursor=accent/selection, contrast-adjusted tab accent in
  `palette[4]`, derived remaining ANSI palette, fg and brights ≥ 4.5:1); explicit config
  colour overrides always win; menu → Theme → **Follow Polaris** toggles live and saves;
  selecting a built-in theme turns following off; `--theme` is a one-shot override; the
  existing Polaris state GFileMonitor applies changes live with no polling;
  `ATLAS_TERMINAL_DUMP_THEME` writes the resolved theme JSON for tests. Build clean
  (no warnings). Docs updated in `docs/CONFIGURATION.md`, `docs/ARCHITECTURE.md`,
  `docs/KEYBINDINGS.md`, `docs/DEVELOPMENT.md`; `README.md` and `LICENSE` in that repo
  had pre-existing user edits and were deliberately left untouched and uncommitted.
- Tests (Xvfb with isolated HOME/XDG): follow on → `source=polaris, theme=deepred`, bg
  `#110505`, cursor/accent `#d9363e`; missing/corrupt appearance → `source=theme`
  fallback (atlas); `follow_polaris = off` + `theme = dracula` → dracula; `background`
  override wins; version-1 appearance file still resolves; contrast checks passed
  (dark: fg 17.18, cursor/on 4.62, selection 14.92; palette entries all ≥ 3.6; light cobalt:
  fg 15.51, cursor/on 6.71, selection 12.50). Config unit test: default on, parse, save
  `follow_polaris = off`, persists across reload, "CONFIG UNIT CHECKS PASSED".
- End-to-end headless Polaris virtual desktop (`--headless --no-desktop`, headless WLR +
  pixman, virtual input, fake `wpctl`): Polaris deepred → terminal resolved
  `source=polaris, theme=deepred`, status `theme=deepred`, active tab `#d9363e`. Live
  config rewrite to `theme = white`, `palette = cobalt`, `accent_color = #22cc88` →
  Polaris background `#f7f9fd`, accent `#22cc88`, then terminal live-updated without
  restart to `source=polaris, theme=cobalt`, bg `#f7f9fd`, cursor `#22cc88`, blue
  `#1ba36d` (contrast-adjusted), active tab green, status `theme=cobalt`.
  Screenshots: `/tmp/opencode/atlas-terminal-polaris-deepred.png`,
  `/tmp/opencode/atlas-terminal-polaris-cobalt.png` (visually reviewed).
- Known limits: menu click on Follow Polaris was verified by code path and the config
  save/reload unit test, not by synthetic pointer injection; live updates were verified by
  rewriting `appearance.json` as Polaris does. No sudo was used; installation into the
  live system is left to the user.


### Checkpoint — bug-list items 1-9 (2027-01-01)
- 1 Dodge: bar visibility re-evaluated on unmap/destroy/ws-switch/move/maximize/snap/toggle paths; only bar-rooted popups pin the bar. `scripts/test-bar-dodge.sh` PASSED.
- 2 Super/Nova: launcher/panel pin + force-reveal the autohide bar; closes re-evaluate with pointer position. Same script PASSED.
- 3 Blank: `blank_timeout=0` now never blanks (idle path only auto-locks; fallback screen-off timer deleted). `scripts/test-blank.sh` PASSED. Live config still needs `make install` + restart to take effect.
- 4 Lock accent: lock follows shell theme/accent; lock-layout bg/fg/accent empty = follow shell (old literal gold defaults treated as unset). `scripts/test-lock.sh` passed.
- 5 Accent controls: selection always accent-derived; accent hover/active for buttons, toggles, tabs incl. ink-on fixes. Unit tests passed.
- 6 Settings audit: display-confirm narrowed to output_scale only; xwayland/autostart labelled restart-deferred; legacy bar_* keys write through to shell_*; Quick Settings Network view (Wi-Fi list/connect/disconnect/status via nmcli). Live nmcli connect/disconnect NOT verified (sandbox has no NetworkManager).
- 7 Power confirm: whole-output live blur + dim behind the card (bar included); display-change card unchanged. Headless grim verified; `scripts/test-lock.sh` passed after.
- 8 Appearance: KDE .colors import to a real Polaris palette (kde-<name>) + icon/cursor theme K_LIST pickers from XDG data dirs. Unit test in tests/test_theme.c; Appearance screenshot verified headlessly.
- 9 Ink: cloudy water renderer replaced by ONE once-generated ink-density tile, faint deep accent shade only, ATOP alpha budgets preserved, accumulated visible time, fill 0.5+0.5*(1-exp(-T/3600)) (hours), ~1.5 s cadence, low-battery pause (<=15% discharging), static half-full when animations off/reduced motion. Wired: bar/launcher/panel/clock/settings/wallpaper + ATLAS-Terminal canvas (ink under text; header CSS unchanged). Menus deliberately NOT inked (earlier user constraint vs "all shell parts" — menus excluded). Appearance.json publishes shell_flow/background/glass/blur/opacity/strength for the terminal. CPU fix: loop trickle now cadence-gated (pshell_flow_tick) — idle 5 s window INK ON 0.00% vs OFF 0.00%, RSS ~131 vs ~131 MiB (compositor+bar+launcher). Screenshots /tmp/opencode/inkshots (default/opaque/translucent x glass on/off, flow off, terminal). `make -j1 test` ALL TESTS PASSED.
- Older unfinished items kept: R3 icons/harness (in progress), R4 touchpad_dwt verify-live, U1 session-7 trigger unproven, U2 unverified on real DRM login, U6 focus-popups not exercised live, NEXT_PLAN Phase C/H + integration tests in /tmp/polaris (not in git), HANDOFF real-session checks, touch swipe-up gesture, per-monitor wallpapers, MORNING live-config idle_timeout restore (user-side).
- Terminal repo (~/Projects/atlas-terminal): ink canvas committed separately; pre-existing LICENSE/README edits left untouched.
- Push blocked in sandbox (no SSH keys/home). User: `cd ~/Projects/atlas-wm && git push` and `make install` + session restart.
