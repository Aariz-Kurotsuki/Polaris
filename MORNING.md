# Polaris — final report

_Last updated: 2026-12-29 (Round 4). Everything is committed and pushed to `origin/main`
(HEAD `9271480`). Built and tested under `/home/artix/Projects/atlas-wm` per `PLAN.md`
and `AGENTS.md`; per-step details and earlier rounds are in `PROGRESS.md`._

## Current state (short)

- **All planned phases A–H are implemented, unit-tested, headless-verified and pushed.**
  This tree also carries the later real-use fixes: modal display confirm overlay, Settings
  numeric clicks and 45 px bar, drag/resize from tiled/maximized with Super drag, cursor
  restore, Super tap vs hold, coalesced/optimistic brightness OSD, Settings
  Personalization page with pointer/touchpad controls, glass strength, window
  transparency, client-side decoration support (no duplicate browser headers), and
  **KDE-style per-window rules** (`window_rules`).
- `make -j1` builds clean (no warnings) and `make -j1 test` passes (ALL TESTS PASSED).
- **The installed system binaries are older than this tree.** All fixes/features above
  take effect only after reinstalling — command below.

## What changed since the last report (HEAD `33584b5` → `9271480`)

- **Stall logging, coalesced state updates, cursor restore** (`106a88d`) — reduced
  event-loop stalls, coalesced notification/state writes, cursor restored on focus/app
  changes.
- **Drag/resize from tiled/maximized, edge zones, Super drag** (`e7f666e`) — move or
  resize any normal window with modifier+drag, including tiled/maximized ones.
- **Display confirm overlay, Settings numeric clicks, 45 px bar** (`33883ba`) —
  centred modal Keep/Revert card at constant physical size; clicking the left/right half
  of Settings numeric cells decrements/increments; default taskbar height 45.
- **Super tap vs hold** (`9593b61`) — Super opens the launcher only on a quick
  tap; holding Super for shortcuts never opens it.
- **Brightness OSD** (`d6b5456`) — optimistic target with serialized, coalesced
  logind writes so rapid brightness presses no longer leave the OSD stuck.
- **Personalization + pointer/touchpad + glass/transparency** (`06f1722`) —
  Appearance renamed Personalization (alias Appearance) with `glass_strength` and
  `window_transparency`; Input adds pointer speed, acceleration, scroll factor,
  touchpad tap-and-drag and disable-while-typing; all live via `set-config`.
- **Client-side decorations** (`336da0e`) — honour explicit CLIENT_SIDE
  `xdg-decoration` requests so browsers with their own header are not wrapped in a
  second Polaris titlebar; server-side/undecorated clients keep the Polaris titlebar.
- **Window rules** (`9271480`) — new `window_rules` key (one line, `;`-separated
  rules, comma clauses). Match `app_id`, `title` or `role` (case-insensitive `*`/`?`
  globs); actions `float`, `tile`, `maximize`, `no-titlebar`, `opacity=10..100`,
  `workspace=1..9` and initial geometry `x`/`y` (work-area relative), `w`/`h`.
  Later matching rules override earlier ones. Placement runs on window open;
  `no-titlebar` and `opacity` refresh open windows on config reload. New
  Settings page **Window rules** (alias `Rules`) edits the line. The compositor also
  now arranges the target workspace on switch so windows placed on another workspace get
  tile geometry.

## Install command (not run — needs sudo)

The binaries currently in `/usr/local/bin` and the session entry are from an earlier
build. To install this verified tree (keeps the existing `/usr/share/wayland-sessions`
location; Settings entry goes to `/usr/local/share/applications`):

```sh
cd ~/Projects/atlas-wm
make -j1 && sudo make install PREFIX=/usr/local SESSIONDIR=/usr/share/wayland-sessions
```

After installing, start a new Polaris session (or log out and pick **Polaris** at the
display manager) to pick up this build.

## Verified on this tree (headless, isolated temp HOME/XDG)

- `make -j1` clean; `make -j1 test` ALL TESTS PASSED (config tests now cover
  window-rule defaults/apply/format/newline rejection/glob/parser/clamps/capacity/matcher/
  file round-trip).
- **Window rules** (`/tmp/opencode/ruletest/run.sh`, custom Wayland client, 23/23
  checks): float geometry with 24 px titlebar, `no-titlebar`, later-rule override,
  title glob match, maximize, default/`tile` tiling and split widths (694/568), `tile`
  ignored when workspace tiling is off, `workspace=2` placement + switch geometry,
  opacity 50 blend verified numerically against expected blend and live reload to 100,
  open-window reload adding `no-titlebar` + opacity 40, invalid rules logged
  warnings without crashing. Settings `--section Rules` opened and rendered
  headlessly; `--print` showed updated values after `set-config`.
- **Glass visibility** (`/tmp/opencode/glassvis/run.sh`): taskbar glass on vs off mean
  abs diff 24.33 (max 101, 66.3% pixels changed); taskbar menu isolated bbox mean diff
  18.08 (max 36, 97.3% changed) and tint follows the wallpaper colour. No tuning needed.
- **CSD** (`/tmp/opencode/csdtest/run.sh`, re-run after window rules): CLIENT_SIDE
  configured mode 1 with full 320×200 window (no title offset); SERVER_SIDE mode 2 and
  no-decoration client kept the 24 px titlebar (320×176).
- **Personalization/Input/glass/transparency**, **Super tap/hold**, **OSD brightness**,
  **Settings numeric clicks**, **confirm overlay**, **cursor restore**: each verified with
  its headless harness under `/tmp/opencode/` (details in `PROGRESS.md`) and re-checked
  where touched; Super tap/hold and CSD re-run clean after the latest changes.
- Earlier Round 2/3 suites (M1–M9, clock, settings, services, wallpaper, look, nested,
  isolation, mesh, notification settings, taskbar styles) remain in `PROGRESS.md`.

## Measured numbers (headless pixman 1280×720, isolated HOME/XDG)

Prior baseline (still representative; numbers fluctuate with host load):

| Metric | Before (early tree) | After (Round 3) |
| --- | --- | --- |
| IPC socket ready | 273.8 ms | 24.7 ms |
| Output ready | 414.7 ms | 157.6 ms |
| Bar first frame mapped | 1315.1 ms | 326.4–252.9 ms |
| Launcher visible (steady) | — | median ~79 ms (75–118 ms) |
| PSS with launcher+desktop | 28.0 MB | 32.9 MB |
| Idle CPU (12 s) | 0.033% | 0.250% (noisy host) |
| Open/close cycles | — | 60 cycles 4.9 s, rc 0 |

Window rules add one parse on init/reload (<= 32 rules, negligible) and no per-frame work.
Real GPU/GLES2 performance was not measured.

## UNVERIFIED (not exercised here — need your real session)

- Real display-manager/TTY login and real Polaris session with the **newly installed**
  binaries; real DRM/GPU behaviour and HD 3000 smoothness/stutter.
- Real hardware keyboard/pointer/touchpad feel: pointer speed/acceleration, natural
  scroll, scroll factor, tap-to-click/tap-drag/disable-while-typing, drag/resize from
  tiled/maximized, titlebar drag/resize feel, Super tap comfort and hold behaviour.
- Real cursor behaviour: cursor ghost after closing an app, DRM cursor plane, cursor
  restoration on focus/app changes.
- Real brightness/volume OSD with rapid presses (tests block real brightness writes);
  lid switch, VT switching, multi-output.
- Display scale prompt (Keep/Revert countdown) feel on the real desktop.
- Visual look/smoothness of glass strength, window transparency, and the single-header
  browser window with your actual browser(s) (Wayland vs XWayland).
- Window rules with real apps: app_id/title matching (and X11 `role` via Xwayland),
  per-window opacity/no-titlebar look, live reload on the real desktop.
- Installed `polaris-settings.desktop` in the live launcher/desktop menus; nested Polaris
  inside the live Mango session; mesh with real neighbour apps; real D-Bus urgency
  values; real reboot/poweroff dispatch (suspend was verified once earlier).

## Good to know

- **Live blur behind windows:** implemented on SceneFX 0.5 and merged to `main`. The
  compositor blurs the live backdrop on the GPU for Polaris chrome and translucent app
  windows (rounded frame including title bar), and the shared CPU-blurred wallpaper cache
  is not generated or published while GPU glass is active. The compositor requires
  EGL/GLES2 (no pixman renderer fallback). Matched nested real-i915 drag on the HD 3000
  passed smoothness (~61 fps, p95 gap 17.9–18.1 ms, no gaps >25 ms, within ~1 CPU point of
  Mango blur-on); real DRM/login remains unverified.
- Tab/Super and nested/headless launch commands and escape hatch are in the README/user
  guide; nested defaults to the Alt modifier and `/tmp/polaris-nested-$(id -u)`.
- `~/Projects/AGENTS.md` and `~/Projects/REPOS.md` were left untouched; Polaris still
  needs adding to `REPOS.md` (and optionally notes in `~/artix/AGENTS.md`).
- The old `/tmp/opencode/core.polaris` coredump is still on disk and can be deleted.
- Key commits: `106a88d` → `e7f666e` → `33883ba` → `9593b61` → `d6b5456` →
  `06f1722` → `336da0e` → `9d3d540` → `f6bbcd9` → `9271480`. All pushed to
  `origin main`.

## Questions for you

1. Want me to add Polaris to `~/Projects/REPOS.md` / `~/artix/AGENTS.md` (needs your OK to
   edit them)?
2. Should the headless/integration scripts under `/tmp/opencode` be copied into the
   repo (e.g. `tests/integration/`) so they survive a reboot?
3. Is IPC sufficient for window-list/screenshot, or do you want `wlr-protocols` XMLs
   provided for foreign-toplevel-management + screencopy?
4. Anything you want adjusted after trying the reinstalled session (window rules feel,
   glass strength/transparency, touchpad feel, Super hold/tap, cursor, OSD)?
## Round 4 — GPU glass (merged to `main`)

SceneFX 0.5 GPU blur, rounded corners and shadows behind Polaris chrome and translucent
app windows (full rounded frame including title bar; shell glass clients keep alpha
masks) are merged to `main`. The CPU-blurred wallpaper cache is not published while GPU
glass is on; the SceneFX mask-detach and second-confirm crashes are fixed; a `dladdr`
symbol-binding guard rejects a mismatched SceneFX/wlroots binding at startup; open
menus/cards redraw on live `glass` toggles. Verification: `make -j1` clean with
`-Werror`, `make -j1 test` ALL TESTS PASSED, headless dark+light lifecycle PASS,
`scripts/test-isolation.sh` PASS (Xwayland `kill -9`/lazy respawn, BloomX process-group
`SIGKILL`/`SIGHUP`), and a matched nested real-i915 drag benchmark passed smoothness
(Polaris blur-on ~61 fps, p95 gap 17.89–18.12 ms, max 20.71–22.58 ms, zero gaps >25 ms,
drag CPU 6.4–7.3% vs Mango blur-on 5.1–6.5%; blur-off controls confirm blur active in
both). Merged and pushed, not installed system-wide. **Still UNVERIFIED:** real
DRM/HD 3000 session output, real display-manager/TTY login, long-session memory/desktop
 feel on installed binaries; full ASan/stress not rerun (HDD constraint).

## Round 5 — resume point (2026-12-29, HEAD `f76b0e2`)

- `main` pushed to `origin/main`; remote confirms `f76b0e2` (9 commits past
  `prototype-gpu-glass`).
- **Install command (not run — needs sudo):**
  `cd ~/Projects/atlas-wm && make -j1 && sudo make install PREFIX=/usr/local SESSIONDIR=/usr/share/wayland-sessions`
  (`/usr/local/bin/polaris*` is still the stale pre-SceneFX build).
- **Done in Round 5:** taskbar layouts `Nova` / `Orbit` / `Custom`, free taskbar
  edit mode, Settings Normal/Advanced + search, window/desktop/bar/notification/OSD
  options, per-output bars, auto-hide, bar depth/hover polish, `drag_pin` hover fix.
- **Still unverified:** real DRM/HD 3000 session output and desktop feel; real
  display-manager/TTY login; long-session memory; real multi-monitor/mixed-DPI
  per-output bars; real notification/OSD appearance feel; blur-drag optimization
  (baseline only: ~6.0–6.9% drag CPU, ~61 fps, p95 18.25 ms); multi-scale
  (`ui_scale` 0.75 / 1.0 / 1.5) screenshot review; BloomX-server-kill crash cause
  still unknown.
