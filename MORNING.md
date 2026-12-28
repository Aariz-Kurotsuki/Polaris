# Polaris — final report

_Last updated: 2026-12-28 ~04:55 (+06). Everything is committed and pushed to
`origin/main` (`git log -1` shows the tip). Built overnight in
`/home/artix/Projects/atlas-wm` per `PLAN.md` and `AGENTS.md`._

## Current state (short version)

> **Round 2 update (2026-12-28 late):** Phases A–G are implemented, verified, committed and
> pushed (HEAD includes Phase G clock rebuild and the bench wording fix). **Installed to the
> system**: all ten `polaris*` binaries and `polaris-session` are in `/usr/local/bin`, and
> `/usr/share/wayland-sessions/polaris.desktop` (absolute Exec/TryExec, validated; nwg-hello
> lists the session as **Polaris**). The headless login-session smoke test through
> `/usr/local/bin/polaris-session` with a minimal display-manager PATH and temporary
> HOME/XDG passed 19/19 (session env vars, private dbus-run-session, bar + desktop children,
> polaris-ctl, spawning `polaris-clock` and `polaris-settings` by name, clock.json, clean
> exit 0, no stale processes). **Real display-manager/TTY login was NOT tested** (would
> require ending the live Mango session) — that is the one remaining UNVERIFIED item for
> login. `make install`/`make uninstall` targets and a self-locating `polaris-session`
> wrapper were added for this. The square taskbar is modernized (pill-shaped start/app/clock/tray surfaces,
> accent ring on the active app; committed 98b66d2 and reinstalled; bench clean).
> Still open: Phase H (constellation mesh/sync) and notification appearance settings.

> **Round 2 update (2026-12-28 ~11:20):** the overnight items below are history; the
> current tree has Round 2 Phases A–B and C1–C3 implemented and verified:
> foundation (foreign-toplevel/screencopy, bar crash retry, bad-config fallback), bottom
> taskbar + quick settings/calendar panel, start menu (`polaris-launcher --menu`), desktop
> icons + right-click context menus, area screenshot (`Super+Shift+S`), the D-Bus
> notification service (`org.freedesktop.Notifications`) with popup cards, history and
> do-not-disturb, and volume/brightness media keys with an auto-hiding OSD plus instance
> lock + D-Bus/process isolation (headless/nested do not claim the session notification
> name by default; busy names are never queued or stolen; one Polaris per runtime dir).
> New `docs/user-guide.md` documents getting started, coexistence, desktop, services,
> config, IPC and troubleshooting. Headless integration suites for B1/B2/B3/C1/C2/C3 and
> the isolation test pass on the normal build; B2/B3/C1/C2/C3/isolation also under
> ASan/UBSan with no sanitizer reports; `make test` passes (ALL TESTS PASSED). Latest
> measurements (normal, headless pixman, `DBUS_SESSION_BUS_ADDRESS` unset): first bar frame
> 162.6 ms, launcher median 94.7 ms (noisy under host load), PSS 28.0 MB with launcher +
> desktop, idle CPU 0.033% total, 500 cycles clean. See `PROGRESS.md` for per-phase
> details (including C3/isolation NOT-verified items) and `NEXT_PLAN.md` for the remaining
> Phase C services and Phases D–H.

- M0–M9, `polaris-settings`, services, clock and the overnight follow-ups are implemented,
  committed and pushed. The tree is clean.
- Unit tests and headless integration suites pass on the final tree (normal and ASan/UBSan
  builds compile clean; ASan integration passes for input and services).
- The overnight alarm was cancelled by you in the clock UI at ~04:40 (`alarm_enabled:
  false`, live process gone). The fallback transient user timer I had left
  (`polaris-wake-fallback.timer`) was still active and I stopped it at 04:41; no clock alarm
  process or Polaris timer remains.
- **Incident at 04:09:** an early probe of the Settings power menu hit a missing `Home`/`End`
  key in my test injector, so navigation landed on **Suspend** and the double Enter ran a
  real `systemctl suspend`. The machine suspended at 04:09:04 and resumed at 04:32:07.
  Fixes: `winput` now has Home/End, and `POLARIS_TEST_POWER_BLOCK=1` on the headless
  backend logs power actions instead of running `systemctl`. Verified afterwards.

## What works (verified)

- **Compositor (`polaris`)**: wlroots 0.20 scene graph with layers background, bottom,
  windows, top (bar), fullscreen, overlay (launcher); tiling/floating, master+stack, gaps,
  9 workspaces, snap halves/quarters, maximize/restore, minimize, fullscreen, Alt+Tab
  (Shift reverses; ISO_Left_Tab fixed), focus, titlebar drag/resize and 3 buttons, borders.
- **Keybinds**: Super tap = start menu; Super+D launcher; Super+Enter terminal; Super+Q
  close; Super+Arrows snap/maximize/restore/minimize; Alt+Tab; Super+T tiling; Super+1..9 /
  Super+Shift+1..9 workspace go/move; Super+F fullscreen; Super+S screenshot;
  Super+Shift+R reload; Super+Shift+E quit. Shift combos now match correctly (test found
  Shift+2 produced `@` and Shift+r `R`). `Ctrl+Alt+F1..F12` are not grabbed (VT switching
  left to kernel/wlroots session).
- **Config**: `~/.config/polaris/config` `key = value`; missing/empty/garbage/2 MB files
  never crash; unknown keys ignored; live reload via inotify and `Super+Shift+R`.
  `keybinds`, `modifier`, `terminal`, `bar_height`, `font`, `ui_scale` (0.75–2.0 live),
  `gaps`, `tiling`, `theme`, `wallpaper`, `pinned`, `autostart`, `output_scale`,
  `mouse_natural_scroll`, `touchpad_natural_scroll`, `touchpad_tap_to_click`,
  `keyboard_layout`, `keyboard_repeat_rate`, `keyboard_repeat_delay`, `xwayland`,
  `lock_enabled`, `idle_timeout`, `lid_action`.
- **XWayland**: lazy start only when an X11 app is spawned (`auto|off`), DISPLAY propagated,
  X11 windows tiled/floating/maximized/restored/closed, override-redirect overlay,
  Xwayland exits with compositor. Virtual-pointer test drags an xmessage by the exact
  (+100,+100) delta, clicks inside, Super+Q closes it.
- **Bar (`polaris-bar`)**: 28 px default (scales with `ui_scale`), start button, pinned apps,
  window tokens, status (volume via wpctl/pactl, wired/wifi network via sysfs, battery via
  sysfs with charging marker, clock), 5 s refresh, empty sources hide; notification
  indicator `N  Title`; restart cap 5 times/minute; CJK/Cyrillic/long titles ellipsize;
  17 windows fit.
- **Launcher (`polaris-launcher`)**: Super tap menu with pinned chips, Super+D type-to-find;
  Enter/click launches via `fork`+`exec` (no shell for `.desktop`); geometry follows
  `ui_scale`; Esc closes; killing it mid-open clears state.
- **Settings (`polaris-settings`)**: sections Appearance, Display, Input, Keybinds, Apps,
  System; live edits through `set-config` IPC (direct config write if no compositor); key
  capture; `--print` / `--section NAME`; pointer sidebar/row clicks verified; System section
  has Log out / Suspend / Reboot / Power off rows that arm on first activation and dispatch
  `power <action> --yes` only on a second consecutive activation (any other key, move,
  click or section change cancels).
- **Services** (inside compositor): notifications ring of 8 + state.json + bar indicator;
  clipboard history ring of 8, max 4096 bytes per entry, consecutive dedupe, memory only
  (never written to disk; state.json stores count only); autostart; idle timer sets
  `"idle": true` and clears on activity/re-arm; lid switch (`ignore|suspend|lock`, lock
  logged-ignored); power (`--yes` required; logout quits; others run
  `systemctl --no-ask-password <action>`); screenshot default path prefers existing
  `$XDG_PICTURES_DIR`, else existing `~/Pictures`, else `~` as
  `polaris-YYYYMMDD-HHMMSS.png`.
- **Clock (`polaris-clock`)**: big clock + date + alarm (default 05:00), `--alarm HH:MM[:SS]`,
  `--ring-now`, `--no-window`; synthesizes a 4 s WAV at
  `$XDG_CACHE_HOME/polaris/alarm.wav`; plays via `pw-play`/`paplay`/`aplay`; auto-stops
  after 600 s; publishes `~/.cache/polaris/clock.json`.
  test-clock.sh verifies alarm firing at +2 s, WAV creation/player invocation, ringing
  state, SIGTERM clearing ringing, `--ring-now`, window map + OCR text.
- **State/IPC/integration**: `state.json` versioned, written only on change, readable while
  stopped (`polaris --status [--json]`, `polaris-ctl --status [--json]`); pinned file atomic
  under `$XDG_STATE_HOME/polaris/` (0600); IPC socket under `$XDG_RUNTIME_DIR/polaris/`
  (dir 0700, owner only, line-oriented, 64 KiB limit, malformed input rejected);
  `~/.local/state/polaris/appearance.json` publishes `theme`, `font`, `ui_scale`.
- **Theme**: own dark `polestar` theme, single theme file (`~/.config/polaris/themes/`),
  no mango sync.
- **Test-only hooks** (off by default): `POLARIS_VIRTUAL_INPUT=1` enables wlroots virtual
  keyboard/pointer for headless tests; `POLARIS_TEST_POWER_BLOCK=1` (headless backend only)
  logs power actions instead of running `systemctl`.

## What does not work / is deliberately not implemented

- **Missing wlr-protocols XMLs**: `wlr-protocols` is not installed on this machine and no
  downloads were allowed. Present/working: xdg-shell, layer-shell (XML copied from
  atlas-bg with MIT header), xdg-decoration / data-device / primary selection / xdg-output
  (via wlroots C API). **Not exposed**: foreign-toplevel-management and screencopy — Polaris'
  own IPC (`windows`, `focus`, `screenshot`, `subscribe`) substitutes for them.
- **Lock screen is off** (per plan: only if safely testable). `lid_action = lock` is accepted
  but logs that it is ignored; `lock_enabled` defaults off.
- **Idle only sets the state flag** (`idle_timeout` → `"idle": true`); no dimming, blanking
  or locking.
- No system tray, no popup notification toasts (bar indicator + `polaris-ctl notifications`
  history only), no brightness control, no tray/theme presets beyond `polestar`, no
  multi-monitor configuration UI, volume only via wpctl/pactl (not native).
- Nothing has been installed system-wide and no display manager/TTY session was set up.

## UNVERIFIED (not actually exercised)

- Real hardware keyboard and pointer input (all input tests use the virtual input hook in a
  headless compositor).
- Touchpad gestures / natural-scroll / tap-to-click on a real touchpad (settings are wired
  to libinput and headless config/set-config is verified; no touchpad hardware input tested).
- Real lid-switch hardware event.
- XWayland pointer **resize** (move/click/close verified; native window drag resize verified).
- Multi-output behaviour.
- Wi-Fi status details: the wireless interface was down / the test machine showed eth only;
  bar status was verified with fake sysfs and with eth, not a real connected Wi-Fi link.
- Clock window keyboard/pointer interaction (Space toggle, arrows ±1/±5 min, click dismiss)
  — code-reviewed and OCR-screenshot verified only. Real 05:00 firing was not observed
  because the alarm was cancelled; firing at +2 s is verified in test-clock.sh.
- Real `reboot` and `poweroff` dispatch (blocked in tests; `suspend` was run for real once by
  the 04:09 incident and worked). `logout` verified.
- Nested Polaris **inside the live mango session** — only verified inside a headless Sway
  parent (`test-nested.sh`). You ran it yourself in fish after the syntax fix; no failure
  was reported.
- Real GPU/GLES2 and hardware performance numbers (measurements are headless pixman).
- VT switching (`Ctrl+Alt+F1..F12`) on a real TTY / display-manager session.

## Measured numbers

From `docs/benchmarks.md` (normal optimized build, headless pixman 1280×720, isolated
HOME/XDG; real hardware/GPU will differ):

| Metric | Target | Measured |
| --- | --- | --- |
| First bar frame | under 1 s | 104 ms |
| Launcher visible | under 100 ms | median 79 ms (114, 79, 87, 72, 72 ms over 5 runs) |
| Idle CPU (30 s) | ~0% | 0.033% total (compositor 0.000%, bar 0.033%) |
| Total PSS (compositor+bar+launcher) | under 200 MB | 23.4 MB (8.4 + 6.9 + 8.1) |
| Memory after 500 open/close | near start | compositor 8.2 MB, bar 9.0 MB |
| Unit tests | all pass | ALL TESTS PASSED |

Binary sizes: polaris 804K, bar 304K, launcher 292K, settings 280K, ctl 116K, clock 244K;
about 12,900 lines of C across the project.

## How to run nested (exact commands)

Nested Polaris uses the Wayland backend, switches the modifier to **Alt**, and moves its own
socket and IPC to **`/tmp/polaris-nested-$(id -u)`** (it does this automatically). The
`HOME`/`XDG_*` below isolate its config/state/cache from your real ones.

### fish

```fish
cd ~/Projects/atlas-wm
set T /tmp/polaris-try
set NRT /tmp/polaris-nested-(id -u)
rm -rf $T $NRT
mkdir -p $T/home $T/run $T/config $T/state $T/cache
chmod 700 $T/run
set RT $XDG_RUNTIME_DIR
test -n "$RT"; or set RT /run/user/1000
set SOCK $WAYLAND_DISPLAY
string match -q '/*' -- $SOCK; or set SOCK $RT/$WAYLAND_DISPLAY
env HOME=$T/home XDG_RUNTIME_DIR=$T/run XDG_CONFIG_HOME=$T/config \
    XDG_STATE_HOME=$T/state XDG_CACHE_HOME=$T/cache \
    WAYLAND_DISPLAY=$SOCK ./build/polaris --nested
```

### bash

```sh
cd ~/Projects/atlas-wm
T=/tmp/polaris-try; NRT=/tmp/polaris-nested-$(id -u)
rm -rf "$T" "$NRT"; mkdir -p "$T"/{home,run,config,state,cache}; chmod 700 "$T/run"
RT=${XDG_RUNTIME_DIR:-/run/user/1000}
case "$WAYLAND_DISPLAY" in /*) SOCK=$WAYLAND_DISPLAY ;; *) SOCK=$RT/${WAYLAND_DISPLAY:-wayland-0} ;; esac
env HOME="$T/home" XDG_RUNTIME_DIR="$T/run" XDG_CONFIG_HOME="$T/config" \
    XDG_STATE_HOME="$T/state" XDG_CACHE_HOME="$T/cache" \
    WAYLAND_DISPLAY="$SOCK" ./build/polaris --nested
```

### Launching clients / controlling the nested instance

From another terminal in the same project dir (keep the isolated HOME/XDG so clients write
state/config to `/tmp/polaris-try`, and point `XDG_RUNTIME_DIR` at the nested runtime dir):

```fish
set T /tmp/polaris-try
set NRT /tmp/polaris-nested-(id -u)
env HOME=$T/home XDG_RUNTIME_DIR=$NRT XDG_CONFIG_HOME=$T/config XDG_STATE_HOME=$T/state XDG_CACHE_HOME=$T/cache ./build/polaris-ctl status
env HOME=$T/home XDG_RUNTIME_DIR=$NRT XDG_CONFIG_HOME=$T/config XDG_STATE_HOME=$T/state XDG_CACHE_HOME=$T/cache ./build/polaris-settings
env HOME=$T/home XDG_RUNTIME_DIR=$NRT XDG_CONFIG_HOME=$T/config XDG_STATE_HOME=$T/state XDG_CACHE_HOME=$T/cache ./build/polaris-clock --alarm 05:10
env HOME=$T/home XDG_RUNTIME_DIR=$NRT XDG_CONFIG_HOME=$T/config XDG_STATE_HOME=$T/state XDG_CACHE_HOME=$T/cache ./build/polaris-ctl quit
```

(Note: my earlier message to you used `$T/run` for clients/quit — that was wrong for
`--nested`; use `/tmp/polaris-nested-$(id -u)`.)

## Escape if frozen

- Click inside the nested Polaris window and press `Alt+Shift+E` (nested modifier is Alt),
  or `Alt` tap then Escape to close the menu/launcher.
- From another terminal: the `polaris-ctl quit` line above, or kill only the nested test
  instance: `pkill -f 'build/polaris --nested'` (never kill mango or its PID).
- On a real/headless session: `Super+Shift+E` or `polaris-ctl quit` with the same
  `XDG_RUNTIME_DIR`. `Ctrl+Alt+F1..F12` VT switching is left untouched.

## Things you need to do / know

1. **`AGENTS.md` and `REPOS.md` were left untouched** as required. Polaris still needs adding
   to `~/Projects/REPOS.md` (and optionally project notes in `~/artix/AGENTS.md`):
   - Project: **Polaris** — local path `/home/artix/Projects/atlas-wm`,
     remote `git@github.com:Aariz-Kurotsuki/Polaris.git`,
     web `https://github.com/Aariz-Kurotsuki/Polaris`, SHA-256.
2. **Other ATLAS repos (not edited):** to sync with Polaris they can optionally read
   `~/.local/state/polaris/appearance.json` (`theme`, `font`, `ui_scale`), fall back to their
   own defaults when missing, and optionally consume `~/.cache/polaris/state.json` or
   `polaris-ctl --json status` (and `~/.cache/polaris/clock.json`).
3. **wlr-protocols**: foreign-toplevel-management and screencopy are missing because the
   XMLs are not installed and nothing was downloaded. If you want them, install
   `wlr-protocols` (or provide the XMLs) and they can be added; current IPC covers window
   list/focus/spawn/screenshot.

## Notes on fixes and quirks

- **XRGB screenshot fix:** opaque XRGB output buffers (XWayland/xterm, swayshot-style
  buffers) were being decoded as ARGB32, giving transparent/wrong colours. They are now
  decoded as `CAIRO_FORMAT_RGB24` when opaque (ARGB32 otherwise) — fixed during M8 and
  verified by OCR reading text from an xterm screenshot.
- **Touchpad / Wi-Fi limitation** (see UNVERIFIED): touchpad config keys are applied to
  libinput devices and persisted, but no hardware touchpad input was exercised; Wi-Fi
  quality was not testable because the wireless interface was down.
- **XWayland pointer status:** move/drag/click/close verified with virtual pointer; resize
  not verified.
- **Bar / launcher / settings clicks:** verified with the virtual pointer — bar start opens
  the launcher and an outside click dismisses it; launcher result-row click launches
  `foot -a clicktest`; Settings sidebar click switches sections, clicking the middle third
  of Mouse natural scroll toggles it on, clicking the right third of UI scale sets
  `ui_scale = 1.05` and persists it to config, Super+Q closes Settings; power rows
  arm/confirm/cancel flow verified with OCR + logs (headless-only test power block).
- **Clock / fallback status:** live `polaris-clock --alarm 05:00` was started at 03:08;
  you cancelled it in the UI ~04:40 (`alarm_enabled: false`, process gone); the transient
  fallback timer `polaris-wake-fallback.timer` was stopped by me at 04:41. No Polaris
  processes or timers remain. Test artifacts remain under `/tmp/polaris/clock-live`.
- **Test scripts location:** the integration scripts (`test-m1.sh` … `test-m9.sh`,
  `test-clock.sh`, `test-settings.sh`, `test-services.sh`, `test-nested.sh`,
  `test-input.sh`, `probe-power-ui.sh`) and `winput` live under `/tmp/polaris/` and are not
  in git; they will vanish on reboot unless moved into the repo.

## Tests run on the final tree

- `make -j2` clean; `make asan -j2` clean.
- `make test` — ALL TESTS PASSED (config, desktop, ipc, state, util unit tests).
- `test-m8.sh` FAIL=0 (XWayland), `test-services.sh` FAIL=0 normal + ASan,
  `test-clock.sh` FAIL=0, `test-nested.sh` FAIL=0 (headless Sway parent),
  `test-settings.sh` FAIL=0, `test-input.sh` FAIL=0 normal + ASan (one timing flake on the
  first ASan run: Super+Q check waited 0.8 s for foot to close under ASan; test now polls
  up to 3 s), `probe-power-ui.sh` FAIL=0.
- Earlier full-suite runs (recorded in `PROGRESS.md`): M1–M9 normal + ASan, stress
  (500 open/close, bar kill/restart cap, crashing client, long/non-English titles), all
  passing.

## Questions for you

1. `AGENTS.md` / `REPOS.md`: add Polaris yourself, or want me to (you'd need to allow
   editing them)?
2. Should the `/tmp/polaris` integration test scripts be copied into the repo (e.g.
   `tests/integration/`) with relative paths so they survive and can be re-run?
3. Is IPC sufficient for window-list/screenshot, or do you want `wlr-protocols` XMLs
   installed/provided for foreign-toplevel-management + screencopy?
4. Next from `NEXT_PLAN.md`: idle dim/blank (and lock screen only if you can help test it on
   hardware), tray/notification history, brightness, multi-monitor, theme presets?
5. Did the nested run work on your side, and what (if anything) looked wrong?
6. The 04:09 suspend incident — anything you want changed beyond the headless-only test
   block already added (e.g. a confirmation in `polaris-ctl power` or disabling
   suspend/reboot/poweroff on the live session until you opt in)?

## Commit/push log (key commits)

`c1ee484` M0 → `f4176a5` M1 → `8eb7112` M2 → `b6002d2` M3 → `3d2a6f8` M4 → `a654efe` M5 →
`3ad68d4` M6 → `14c37b3` M7 → `2689595` M8 → `28fb01e` M9 → `8bfa25f` clock →
`c9b616d` docs → `4f3a2a3` settings/keybinds/touchpad → `a109f8d` services →
`ac389a2` screenshot keybind → `64a27ed` idle re-arm + nested → `f00ec33` virtual input +
Shift/titlebar fixes → `a630c91` XWayland pointer verification → `9b23f20` launcher/settings
pointer verification → `1eb1c03` Settings power menu + headless power block → (this report).
All pushed to `origin main`; no force pushes.